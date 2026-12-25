// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: the health bar and the ability panels for everyone.

// ---------------------------------------------------------------- HUD
//
// While partners play, the HUD is split. With two players the health row
// holds both players' pips, each half height (every other line of the
// game's own pip pictures), the first player on top in their colour and
// the other under it; the ability box is split the same way, the first
// player's power in its top half and the other's in the bottom half, at
// half size. With three or four the health row and the ability box are
// split in quadrants, player 1 top left, 2 bottom left, 3 top right, 4
// bottom right: six pips at half size each way, and the ability box's
// combiner (the two panels and the links between them) at half size, the
// player's power in it, tinted in their colour. The point-star / boss row
// and the lives stay the game's. Drawn every frame over what the game
// draws, in the HUD theme's own pictures (see HudLook); draw_hp_segment and
// func_800BDAA8 draw nothing of their own then. (With HUD Layout on Side by Side
// the game's HUD stays as it is, and a longer one is made of it: draw_long_hud.)

uint32_t hud_picture(uint8_t* rdram, const recomp_context* ctx, uint32_t ids, uint32_t index) {
    return static_cast<uint32_t>(call(rdram, ctx, g_hud_picture, word(rdram, ids + 4 * index))) + 0x10;
}

uint16_t rgba(float r, float g, float b, uint16_t alpha) {
    auto c = [](float v) { return static_cast<uint16_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 31.0f)); };
    return static_cast<uint16_t>((c(r) << 11) | (c(g) << 6) | (c(b) << 1) | (alpha & 1));
}
float luminance(uint16_t px) {
    return (0.30f * ((px >> 11) & 31) + 0.59f * ((px >> 6) & 31) + 0.11f * ((px >> 1) & 31)) / 31.0f;
}

// What the HUD theme's pictures (saveHUDTheme, chosen per save file in the
// file select) say, measured when the box is kept (keep_hud). The game draws
// its pips, icons and stars at the same places in every theme
// (draw_hp_segment, func_800BD460, draw_star_segments); what lies around
// them is the theme's own HUD picture (D_800D52FC[theme]).
//   - The health bar behind a pip, without the slot (bar): where the empty
//     and filled pip pictures agree in one of the bar's colours; elsewhere
//     the same line's, matched to a line that agrees there too (theme 2's
//     bar is in checks), or the HUD's colour beside the pips (x 89) on a
//     line with none.
//   - A solid slot (theme 0's dark oval: each of its lines crosses the pip's
//     middle) is drawn as the slot shades the bar at the line it lands on, so
//     its bands line up with the bar's; any other (an X, a ring, a frame) is
//     drawn smaller as it is.
//   - The ability panels: the theme's combiner (kCombiner) and the pixels in
//     it that are its panels and links (inside: not reached from its edge
//     through the frame's colour on each line), with blank icons in them.
//     Light panels (white, cream) are tinted as panel_tint does; dark ones
//     (theme 4's LCD frames) have their lines recoloured instead.
// The bar's own colour by HUD line beside the pips (lines 4-29), as the
// picture has it (x 89, between the lives and the pips): the bar on a line
// the pips' pictures cover whole.
constexpr uint32_t kBandX = 89;

struct Rect {
    uint32_t x, y, w, h;
};
// Each theme's combiner as its HUD picture draws it around the icons' places
// (the two 24x32 panels at kPanelX, line 7): the panels with the links
// between them. The game never addresses it (only the icons inside), so it
// is measured from the five pictures, as crystal_tracker's lives boxes are.
constexpr Rect kCombiner[5] = {
    {226, 4, 64, 38}, {225, 5, 68, 36}, {225, 5, 66, 36}, {222, 2, 73, 41}, {224, 4, 68, 38}};
constexpr uint32_t kPanelY = 7, kPanelW = 24, kPanelH = 32;

struct HudLook {
    uint16_t bar[26][20] = {};
    bool solid = false;
    float pip_brightest = 0.0f;  // of the filled pip where it is not the bar (its tint is scaled to it)
    Rect comb = kCombiner[0];
    uint16_t box[kBoxH][kBoxW] = {};  // the kept box with blank panels
    bool inside[kBoxH][kBoxW] = {};
    bool light = true;
    uint16_t inner = 0;  // the blank panel's colour
    float box_brightest = 0.0f;
};
HudLook g_look;

// The game draws all of its HUD anew (another style): what was kept is of the old.
bool g_hud_new = false;

uint32_t hud_theme(uint8_t* rdram) {
    const uint32_t theme = word(rdram, kHudTheme);
    return theme < 5 ? theme : 0;
}

uint16_t& hud_px(uint8_t* rdram, uint32_t x, uint32_t y) {
    return half(rdram, kHudImage + y * kHudRowBytes + x * 2);
}
uint16_t pic_px(uint8_t* rdram, uint32_t pic, uint32_t w, uint32_t r, uint32_t c) {
    return half(rdram, pic + (r * w + c) * 2);
}

// A player's panel: its white made a pale shade of the player's colour, so
// whose ability is whose shows at a glance.
uint16_t panel_tint(uint16_t px, int player) {
    const float r = ((px >> 11) & 31) / 31.0f, g = ((px >> 6) & 31) / 31.0f, b = ((px >> 1) & 31) / 31.0f;
    if (std::min({r, g, b}) < 0.85f) return px;
    const Rgb t = hud_colour(player);
    const float k = 0.35f;
    return rgba(r * (1.0f - k + k * t.r), g * (1.0f - k + k * t.g), b * (1.0f - k + k * t.b), px);
}
// A pixel recoloured in a player's colour by its brightness.
uint16_t lit_tint(uint16_t px, int player, float brightest) {
    const Rgb t = hud_colour(player);
    const float l = std::min(1.0f, luminance(px) / brightest * 1.05f);
    return rgba(t.r * l, t.g * l, t.b * l, px);
}
uint16_t box_tint(uint16_t px, int player) {
    if (g_look.light) return panel_tint(px, player);
    return px == g_look.inner || g_look.box_brightest <= 0.0f ? px : lit_tint(px, player, g_look.box_brightest);
}
bool in_panels(uint32_t x, uint32_t y) {
    return x >= kBoxX && x < kBoxX + kBoxW && y >= kBoxY && y < kBoxY + kBoxH && g_look.inside[y - kBoxY][x - kBoxX];
}

void measure_pips(uint8_t* rdram, const recomp_context* ctx, uint32_t theme) {
    HudLook& k = g_look;
    const uint32_t empty = hud_picture(rdram, ctx, kHudPipIds, theme * 2);
    const uint32_t full = hud_picture(rdram, ctx, kHudPipIds, theme * 2 + 1);
    auto e = [&](uint32_t r, uint32_t c) { return pic_px(rdram, empty, 20, r, c); };
    // The bar's colours: the HUD picture's beside the pips (a colour of the
    // two pictures alone, where theme 1's X and ring cross, is not the bar).
    std::vector<uint16_t> beside;
    for (uint32_t y = 4; y < 30; y++) {
        for (uint32_t x = 80; x < 220; x = x == 89 ? 210 : x + 1) {
            const uint16_t px = hud_px(rdram, x, y);
            if (std::find(beside.begin(), beside.end(), px) == beside.end()) beside.push_back(px);
        }
    }
    bool bar_known[26][20];
    for (uint32_t r = 0; r < 26; r++) {
        for (uint32_t c = 0; c < 20; c++) {
            bar_known[r][c] = e(r, c) == pic_px(rdram, full, 20, r, c) && std::find(beside.begin(), beside.end(), e(r, c)) != beside.end();
        }
    }
    auto known = [&](int r, int c) { return bar_known[r][c]; };
    for (int r = 0; r < 26; r++) {
        for (int c = 0; c < 20; c++) {
            if (known(r, c)) {
                k.bar[r][c] = e(r, c);
                continue;
            }
            int beside = -1;
            for (int d = 1; d < 20 && beside < 0; d++) {
                if (c - d >= 0 && known(r, c - d)) beside = c - d;
                else if (c + d < 20 && known(r, c + d)) beside = c + d;
            }
            if (beside < 0) {
                k.bar[r][c] = g.hud_band[r];
                continue;
            }
            k.bar[r][c] = e(r, beside);
            for (int d = 1; d < 26; d++) {
                const int rr = r - d >= 0 && known(r - d, c) && known(r - d, beside) && e(r - d, beside) == e(r, beside) ? r - d
                               : r + d < 26 && known(r + d, c) && known(r + d, beside) && e(r + d, beside) == e(r, beside) ? r + d
                                                                                                                         : -1;
                if (rr >= 0) {
                    k.bar[r][c] = e(rr, c);
                    break;
                }
            }
        }
    }
    k.solid = true;
    k.pip_brightest = 0.0f;
    for (uint32_t r = 0; r < 26; r++) {
        bool slot = false;
        for (uint32_t c = 0; c < 20; c++) {
            slot = slot || e(r, c) != k.bar[r][c];
            const uint16_t f = pic_px(rdram, full, 20, r, c);
            if (f != k.bar[r][c]) k.pip_brightest = std::max(k.pip_brightest, luminance(f));
        }
        if (slot && e(r, 10) == k.bar[r][10]) k.solid = false;
    }
}

void measure_box(uint8_t* rdram, const recomp_context* ctx, uint32_t theme) {
    HudLook& k = g_look;
    const uint32_t blank = hud_picture(rdram, ctx, kHudIconIds, theme * 10);
    for (uint32_t y = 0; y < kBoxH; y++) {
        for (uint32_t x = 0; x < kBoxW; x++) {
            const uint32_t hx = kBoxX + x, hy = kBoxY + y;
            uint16_t px = g.hud_box[y * kBoxW + x];
            for (uint32_t panel = 0; panel < 2; panel++) {
                if (hx >= kPanelX[panel] && hx < kPanelX[panel] + kPanelW && hy >= kPanelY && hy < kPanelY + kPanelH) {
                    px = pic_px(rdram, blank, kPanelW, hy - kPanelY, hx - kPanelX[panel]);
                }
            }
            k.box[y][x] = px;
            k.inside[y][x] = false;
        }
    }
    // The combiner's panels: what its frame's colour (the line's, left of it)
    // does not reach from its edge.
    const Rect c = k.comb = kCombiner[theme];
    std::vector<uint8_t> reached(c.w * c.h, 0);
    std::vector<std::pair<uint32_t, uint32_t>> todo;
    for (uint32_t x = 0; x < c.w; x++) todo.insert(todo.end(), {{x, 0}, {x, c.h - 1}});
    for (uint32_t y = 0; y < c.h; y++) todo.insert(todo.end(), {{0, y}, {c.w - 1, y}});
    while (!todo.empty()) {
        const auto [x, y] = todo.back();
        todo.pop_back();
        if (x >= c.w || y >= c.h || reached[y * c.w + x]) continue;
        const uint32_t by = c.y + y - kBoxY;
        if (k.box[by][c.x + x - kBoxX] != k.box[by][c.x - 1 - kBoxX]) continue;
        reached[y * c.w + x] = 1;
        todo.insert(todo.end(), {{x + 1, y}, {x - 1, y}, {x, y + 1}, {x, y - 1}});
    }
    std::vector<std::pair<uint16_t, int>> count;
    for (uint32_t i = 0; i < kPanelW * kPanelH; i++) {
        const uint16_t px = half(rdram, blank + 2 * i);
        auto it = std::find_if(count.begin(), count.end(), [&](const auto& n) { return n.first == px; });
        if (it == count.end()) count.push_back({px, 1});
        else it->second++;
    }
    k.inner = std::max_element(count.begin(), count.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
    k.light = panel_tint(k.inner, 0) != k.inner;
    k.box_brightest = 0.0f;
    for (uint32_t y = 0; y < c.h; y++) {
        for (uint32_t x = 0; x < c.w; x++) {
            if (reached[y * c.w + x]) continue;
            k.inside[c.y + y - kBoxY][c.x + x - kBoxX] = true;
            k.box_brightest = std::max(k.box_brightest, luminance(k.box[c.y + y - kBoxY][c.x + x - kBoxX]));
        }
    }
}

// The ability box as the picture had it (kept while split), the bar's
// colour beside the pips, and what the theme's pictures say.
void keep_hud(uint8_t* rdram, const recomp_context* ctx) {
    if (std::exchange(g_hud_new, false)) g.hud_box.clear();
    if (!g.hud_box.empty()) return;
    g.hud_box.resize(kBoxW * kBoxH);
    for (uint32_t y = 0; y < kBoxH; y++) {
        for (uint32_t x = 0; x < kBoxW; x++) g.hud_box[y * kBoxW + x] = hud_px(rdram, kBoxX + x, kBoxY + y);
    }
    for (uint32_t y = 0; y < 26; y++) g.hud_band[y] = hud_px(rdram, kBandX, 4 + y);
    const uint32_t theme = hud_theme(rdram);
    measure_pips(rdram, ctx, theme);
    measure_box(rdram, ctx, theme);
}

// A pixel of a smaller pip: (sr, sc) of the pip's pictures, landing on line
// `line` of the bar at its column `col`. Behind it the bar's own pattern
// where it is; a filled pip is recoloured where it is not the bar (the
// theme's frame and background stay), by brightness; an empty slot as the
// theme draws it (see HudLook).
uint16_t pip_px(uint8_t* rdram, uint32_t empty, uint32_t full, int player, bool filled, uint32_t line, uint32_t col,
                uint32_t sr, uint32_t sc) {
    const HudLook& k = g_look;
    if (filled) {
        const uint16_t f = pic_px(rdram, full, 20, sr, sc);
        return k.pip_brightest > 0.0f && f != k.bar[sr][sc] ? lit_tint(f, player, k.pip_brightest) : k.bar[line][col];
    }
    const uint16_t e = pic_px(rdram, empty, 20, sr, sc);
    if (e == k.bar[sr][sc]) return k.bar[line][col];
    return k.solid ? pic_px(rdram, empty, 20, line, 10) : e;
}

// Pip i of a player, half height, at HUD line `top`.
void draw_half_pip(uint8_t* rdram, const recomp_context* ctx, int player, int i, bool filled, uint32_t top) {
    keep_hud(rdram, ctx);
    const uint32_t theme = hud_theme(rdram);
    const uint32_t empty = hud_picture(rdram, ctx, kHudPipIds, theme * 2);
    const uint32_t full = hud_picture(rdram, ctx, kHudPipIds, theme * 2 + 1);
    const uint32_t x0 = 90 + 20 * static_cast<uint32_t>(i);
    for (uint32_t r = 0; r < 13; r++) {
        const uint32_t line = std::min<uint32_t>(25, top - 4 + r);
        for (uint32_t c = 0; c < 20; c++) hud_px(rdram, x0 + c, top + r) = pip_px(rdram, empty, full, player, filled, line, c, 2 * r, c);
    }
}

// A player's quadrant of the health row (three or four players): six pips
// at half size each way, 10 x 13, from `x0`, `top`, on the bar as it is
// there (its pattern repeats with the pips, every 20). `shown`: -1 nobody
// plays it (the bar only).
void draw_quarter_pips(uint8_t* rdram, const recomp_context* ctx, int player, int shown, uint32_t x0, uint32_t top) {
    keep_hud(rdram, ctx);
    const uint32_t theme = hud_theme(rdram);
    const uint32_t empty = hud_picture(rdram, ctx, kHudPipIds, theme * 2);
    const uint32_t full = hud_picture(rdram, ctx, kHudPipIds, theme * 2 + 1);
    for (uint32_t r = 0; r < 13; r++) {
        const uint32_t line = top + r - 4;
        for (uint32_t c = 0; c < 60; c++) {
            const uint32_t col = (x0 - 90 + c) % 20;
            const int pip = static_cast<int>(c / 10);
            hud_px(rdram, x0 + c, top + r) = shown < 0 ? g_look.bar[line][col]
                                                       : pip_px(rdram, empty, full, player < 0 ? 0 : player, pip < shown, line, col,
                                                                2 * r, 2 * (c % 10));
        }
    }
}

// The ability box (two 24x32 panels at x 228 and 264) split into rows as
// the health is: the first player's power on the top half, the other's on
// the bottom half, each laid out as the game lays one player's out (first
// icon in the left panel, a combo's second in the right), at half size.
// The panels (with their frame and links) are tinted with each half's
// player colour.
void draw_ability_rows(uint8_t* rdram, const recomp_context* ctx, const uint32_t power[2], const int player[2]) {
    const uint32_t theme = hud_theme(rdram);
    keep_hud(rdram, ctx);
    for (uint32_t y = 0; y < kBoxH; y++) {
        for (uint32_t x = 0; x < kBoxW; x++) {
            const uint16_t px = g_look.box[y][x];
            hud_px(rdram, kBoxX + x, kBoxY + y) = g_look.inside[y][x] ? box_tint(px, player[kBoxY + y < kBoxMiddle ? 0 : 1]) : px;
        }
    }
    for (int row = 0; row < 2; row++) {
        uint32_t p = power[row] > 37 ? 0 : power[row];
        const uint32_t icons[2] = {byte_at(rdram, kPowerIcons + p * 2), byte_at(rdram, kPowerIcons + p * 2 + 1)};
        for (uint32_t panel = 0; panel < 2; panel++) {
            if (icons[panel] == 0 || icons[panel] > 9) continue;
            const uint32_t src = hud_picture(rdram, ctx, kHudIconIds, theme * 10 + icons[panel]);
            const uint32_t dst = kHudImage + ((kPanelY + 16 * static_cast<uint32_t>(row)) * 320 + kPanelX[panel] + 6) * 2;
            for (uint32_t r = 0; r < 16; r++) {
                for (uint32_t c = 0; c < 12; c++) {
                    half(rdram, dst + r * kHudRowBytes + c * 2) =
                        panel_tint(half(rdram, src + (2 * r * 24 + 2 * c) * 2), player[row]);
                }
            }
        }
    }
}

// The combiner in the ability box (kCombiner: the two panels with the links
// between them) on the box's frame, whose colour is the same along a line
// (left of the combiner). In quadrants each player's is drawn at half size,
// the four of them around the combiner's middle with two lines between, the
// frame left as it is around them; the panels' pictures (24 x 32 at kPanelX,
// line 7) at 12 x 16.
void draw_ability_quadrants(uint8_t* rdram, const recomp_context* ctx, const bool present[kPlayers],
                            const uint32_t power[kPlayers]) {
    const uint32_t theme = hud_theme(rdram);
    keep_hud(rdram, ctx);
    const Rect c = g_look.comb;
    const uint32_t w = c.w / 2, h = c.h / 2;
    const uint32_t qx[2] = {c.x + c.w / 2 - w - 1, c.x + c.w / 2 + 1}, qy[2] = {c.y + c.h / 2 - h - 1, c.y + c.h / 2 + 1};
    // The box: its frame alone, line by line.
    for (uint32_t y = 0; y < kBoxH; y++) {
        const uint16_t frame = g_look.box[y][c.x - 1 - kBoxX];
        for (uint32_t x = 0; x < kBoxW; x++) {
            const uint32_t hx = kBoxX + x, hy = kBoxY + y;
            const bool in_comb = hx >= c.x && hx < c.x + c.w && hy >= c.y && hy < c.y + c.h;
            hud_px(rdram, hx, hy) = in_comb ? frame : g_look.box[y][x];
        }
    }
    for (int player = 0; player < kPlayers; player++) {
        if (!present[player]) continue;
        const uint32_t ox = qx[player / 2], oy = qy[player % 2];
        for (uint32_t y = 0; y < h; y++) {
            for (uint32_t x = 0; x < w; x++) {
                const uint32_t sx = c.x + 2 * x, sy = c.y + 2 * y;
                if (in_panels(sx, sy)) hud_px(rdram, ox + x, oy + y) = box_tint(g_look.box[sy - kBoxY][sx - kBoxX], player);
            }
        }
        const uint32_t p = power[player] > 37 ? 0 : power[player];
        const uint32_t icons[2] = {byte_at(rdram, kPowerIcons + p * 2), byte_at(rdram, kPowerIcons + p * 2 + 1)};
        for (uint32_t panel = 0; panel < 2; panel++) {
            if (icons[panel] == 0 || icons[panel] > 9) continue;
            const uint32_t src = hud_picture(rdram, ctx, kHudIconIds, theme * 10 + icons[panel]);
            const uint32_t px0 = ox + (kPanelX[panel] - c.x) / 2, py0 = oy + (kPanelY - c.y + 1) / 2;
            for (uint32_t r = 0; r < 16; r++) {
                for (uint32_t col = 0; col < 12; col++) {
                    hud_px(rdram, px0 + col, py0 + r) = panel_tint(half(rdram, src + (2 * r * 24 + 2 * col) * 2), player);
                }
            }
        }
    }
}

// Who is in the game, with what health and power, by player.
struct HudPlayers {
    bool present[kPlayers] = {};
    int hp[kPlayers] = {};
    uint32_t power[kPlayers] = {};
    int count = 0;
};

HudPlayers hud_players(uint8_t* rdram) {
    HudPlayers h;
    const int lead = lead_person();
    h.present[lead] = true;
    h.hp[lead] = static_cast<int>(std::clamp<int32_t>(static_cast<int32_t>(word(rdram, kHudHpShown)), 0, 6));
    h.power[lead] = word(rdram, kHudPower);
    for_partners([&](int i) {
        const Kirby& p = g.k[i];
        if (!p.active || p.person < 0) return;
        h.present[p.person] = true;
        h.hp[p.person] = g.share.pips[p.person] >= 0 ? g.share.pips[p.person] : static_cast<int>(std::lround(std::clamp(health(rdram, i), 0.0f, 6.0f)));
        h.power[p.person] = get_word(i, kHudPower);
    });
    for (bool b : h.present) h.count += b ? 1 : 0;
    return h;
}

// Side by Side: the HUD's picture up to its lives, a part with six pips and the
// ability panels at full size for each player, and its end, as one long picture
// for HUD Tweaks' drawing (halberd_hud_picture). Where a part starts and ends
// in each theme's picture, the one goes on into the next. It is above the 4 MB
// the game knows of.
constexpr uint32_t kLongHud = 0x80780000, kLongRow = 1024, kHudRows = 48;
constexpr struct {
    uint32_t from, to;
} kHudPart[5] = {{83, 300}, {78, 296}, {76, 292}, {78, 297}, {80, 296}};
uint32_t g_long_hud = 0;  // its columns; 0: there is none

// What it is made of: anew only when that changes.
struct LongHudParts {
    std::array<uint32_t, 1 + 4 * kPlayers> of{};  // the theme; each player's health, ability and color
    std::vector<uint8_t> picture;                 // the game's HUD
    uint32_t width = 0;
} g_long_parts;

bool long_hud_as_it_was(uint8_t* rdram, const HudPlayers& h) {
    std::array<uint32_t, 1 + 4 * kPlayers> of{hud_theme(rdram)};
    for (int player = 0; player < kPlayers; player++) {
        const Rgb t = hud_colour(player);
        const uint32_t at = 1 + 4 * static_cast<uint32_t>(player);
        of[at] = h.present[player] ? 1 + static_cast<uint32_t>(h.hp[player]) : 0;
        of[at + 1] = h.power[player];
        of[at + 2] = rgba(t.r, t.g, t.b, 1);
    }
    const uint8_t* const picture = rdram + (kHudImage - 0x80000000);
    LongHudParts& was = g_long_parts;
    const size_t size = kHudRowBytes * kHudRows;
    if (!g_hud_new && was.width != 0 && was.of == of && std::memcmp(was.picture.data(), picture, size) == 0) return true;
    was.of = of;
    was.picture.assign(picture, picture + size);
    return false;
}

void draw_long_hud(uint8_t* rdram, const recomp_context* ctx, const HudPlayers& h) {
    if (g.hud_split != 0) restore_hud(rdram, ctx);
    // The game's pictures, each time: it loads them and notes their use, which
    // is to be the same on every PC of an online game.
    const uint32_t theme = hud_theme(rdram);
    const auto part = kHudPart[theme];
    const uint32_t empty = hud_picture(rdram, ctx, kHudPipIds, theme * 2);
    const uint32_t full = hud_picture(rdram, ctx, kHudPipIds, theme * 2 + 1);
    hud_picture(rdram, ctx, kHudIconIds, theme * 10);  // (measure_box)
    uint32_t icons[kPlayers][2] = {};
    for (int player = 0; player < kPlayers; player++) {
        const uint32_t power = h.power[player] > 37 ? 0 : h.power[player];
        for (uint32_t panel = 0; panel < 2; panel++) {
            const uint32_t icon = byte_at(rdram, kPowerIcons + power * 2 + panel);
            if (h.present[player] && icon != 0 && icon <= 9) icons[player][panel] = hud_picture(rdram, ctx, kHudIconIds, theme * 10 + icon);
        }
    }
    if (long_hud_as_it_was(rdram, h)) {
        g_long_hud = g_long_parts.width;
        return;
    }
    keep_hud(rdram, ctx);
    uint32_t width = 0;
    auto px = [&](uint32_t x, uint32_t y) -> uint16_t& { return half(rdram, kLongHud + (y * kLongRow + x) * 2); };
    auto copy = [&](uint32_t from, uint32_t to) {
        for (uint32_t y = 0; y < kHudRows; y++) {
            for (uint32_t x = from; x < to; x++) px(width + x - from, y) = hud_px(rdram, x, y);
        }
        width += to - from;
    };
    copy(0, part.from);
    for (int player = 0; player < kPlayers; player++) {
        if (!h.present[player]) continue;
        const uint32_t left = width - part.from;
        copy(part.from, part.to);
        for (uint32_t c = 0; c < 120; c++) {
            const bool filled = static_cast<int>(c / 20) < h.hp[player];
            for (uint32_t r = 0; r < 26; r++) {
                px(left + 90 + c, 4 + r) = filled ? pip_px(rdram, empty, full, player, true, r, c % 20, r, c % 20)
                                                  : pic_px(rdram, empty, 20, r, c % 20);
            }
        }
        for (uint32_t y = 0; y < kBoxH; y++) {
            for (uint32_t x = 0; x < std::min(kBoxW, part.to - kBoxX); x++) {
                const uint16_t p = g_look.box[y][x];
                px(left + kBoxX + x, kBoxY + y) = g_look.inside[y][x] ? box_tint(p, player) : p;
            }
        }
        for (uint32_t panel = 0; panel < 2; panel++) {
            const uint32_t src = icons[player][panel];
            for (uint32_t r = 0; src != 0 && r < kPanelH; r++) {
                for (uint32_t c = 0; c < kPanelW; c++) {
                    px(left + kPanelX[panel] + c, kPanelY + r) = panel_tint(pic_px(rdram, src, kPanelW, r, c), player);
                }
            }
        }
    }
    copy(part.to, 320);
    g_long_hud = g_long_parts.width = width;
}

void draw_split_hud(uint8_t* rdram, const recomp_context* ctx) {
    g_long_hud = 0;
    if (g_hud_picture == nullptr) return;
    HudPlayers h = hud_players(rdram);
    // Side by Side: one who is down or between two rooms keeps the part, with
    // the health it was last seen with, until it drops out.
    static HudPlayers last;
    for (int p = 0; g_options.side_by_side && p < kPlayers; p++) {
        if (h.present[p]) {
            last.hp[p] = h.hp[p], last.power[p] = h.power[p];
        } else if ((g.played >> p & 1) != 0) {
            h.present[p] = true, h.count++;
            h.hp[p] = last.hp[p], h.power[p] = last.hp[p] > 0 ? last.power[p] : 0;
        }
    }
    if (h.count < 2) {
        if (g.hud_split != 0) restore_hud(rdram, ctx);
        return;
    }
    if (g_options.side_by_side) return draw_long_hud(rdram, ctx, h);
    if (h.count == 2) {
        // Rows by player, the first above, wherever they are (the lead's
        // health and power are the game's own).
        g.hud_split = 2;
        int rows[2] = {-1, -1};
        for (int p = 0; p < kPlayers; p++) {
            if (h.present[p]) rows[rows[0] < 0 ? 0 : 1] = p;
        }
        for (int i = 0; i < 6; i++) {
            draw_half_pip(rdram, ctx, rows[0], i, i < h.hp[rows[0]], 4);
            draw_half_pip(rdram, ctx, rows[1], i, i < h.hp[rows[1]], 17);
        }
        const uint32_t power[2] = {h.power[rows[0]], h.power[rows[1]]};
        draw_ability_rows(rdram, ctx, power, rows);
    } else {
        g.hud_split = 4;
        keep_hud(rdram, ctx);
        for (int p = 0; p < kPlayers; p++) {
            draw_quarter_pips(rdram, ctx, p, h.present[p] ? h.hp[p] : -1, p < 2 ? 90 : 150, p % 2 == 0 ? 4 : 17);
        }
        draw_ability_quadrants(rdram, ctx, h.present, h.power);
    }
    word(rdram, kHudPowerDrawn) = word(rdram, kHudPower);
}

// The HUD back as the game draws it for one player.
void restore_hud(uint8_t* rdram, const recomp_context* ctx) {
    g_long_hud = 0;
    if (g.hud_split == 0) return g.hud_box.clear();
    if (g.hud_box.size() == kBoxW * kBoxH) {
        for (uint32_t y = 0; y < kBoxH; y++) {
            for (uint32_t x = 0; x < kBoxW; x++) hud_px(rdram, kBoxX + x, kBoxY + y) = g.hud_box[y * kBoxW + x];
        }
    }
    g.hud_box.clear();
    g.hud_split = 0;
    const int shown = static_cast<int>(word(rdram, kHudHpShown));
    for (int i = 0; i < 6 && g_draw_pip != nullptr; i++) {
        call(rdram, ctx, g_draw_pip, static_cast<uint32_t>(i), i < shown ? 1 : 0);
    }
    word(rdram, kHudPowerDrawn) = 0xFFFFFFFF;  // the game redraws the ability panels
}
