// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// HUD Tweaks' Crystal Tracker (mod.c). In a level with crystal shards, the
// HUD shows the level's three shards under the lives box: each one the
// game has recorded for this level (from the save, or picked up just now)
// filled, the others empty.
//
// Where. The HUD is one 320 x 48 picture (D_800ED510, ovl1_13.c) drawn at
// line 182; the lives box ends six lines above its bottom, and the frame's
// last ten lines below it belong to the next framebuffer, so the box is made
// shorter instead: it is rebuilt from the theme's own picture
// (D_800D52FC[theme], as func_800BDE0C loads it) with its bottom edge moved up
// to line BOX_BOTTOM, the HUD band behind it filled in under it, and the lives
// digits (draw_kirby_lives: 18 x 30 pictures D_800D5460[theme * 10 + digit])
// drawn in it at 4/5 size, area-averaged as the HUD's pictures are drawn. The
// shards go on the band under the box. Being part of the HUD picture, the
// tracker shows and hides with the HUD (cutscenes, the goal room, boss
// intros), and co-op's split HUD, which starts right of the box, leaves it
// alone.
//
// The shards are drawn as the stage select's sketchbook bookmark marks a
// level's (ovl4 func_801543C8_ovl4, its frame from func_801542B8_ovl4: purple
// diamonds, filled when taken, outlined when not): a taken one is a purple
// diamond in four shaded facets lit from the top left (as the health pips
// are), with a dark outline and a glint; one not taken is its outline, the
// inside faintly tinted. They are drawn from their shape at several samples a
// pixel, so their edges are as soft as the game's own pictures', and in
// widescreen, which stretches the HUD picture, narrower.
//
// The data. D_800D6BC8[world * 4 + stage] (bit i, shard i of the level;
// func_80153294_ovl4) is the save's record; func_800B9CB4 sets the bit the
// moment a shard is picked up (ovl7 func_801BE79C_ovl7), so the tracker follows
// within the frame. The level is D_800BE500 (world) and D_800BE504 (stage)
// (game.c, states 11 and 12); a world's last stage is its boss (D_800BE560
// stages per world, func_801532CC_ovl4) and has none.

extern u32 gGameState;
extern u32 D_800BE500, D_800BE504;  // the world, the stage
extern u32 D_800BE560[];            // stages per world
extern u8 D_800D6BC8[][4];
extern s32 D_800D6E88;              // the lives the HUD shows (count + 1)
extern s32 D_800D6EA0;              // what draw_kirby_lives last drew
extern u32 saveHUDTheme;
extern u32 D_800D52FC[];            // [theme]: the HUD picture
extern u32 D_800D5460[];            // [theme * 10 + digit]
extern u32* D_800D0184[];           // the asset banks: [2] the offsets of its images, [3] their place in the ROM
extern u16 D_800ED510[];            // the HUD, RGBA5551
void dma_read(u32 rom, void* to, u32 size);

#define IN_LEVEL 15
#define WORLDS_WITH_SHARDS 6
#define THEMES 5
#define HUD_W 320
#define HUD_H 48
#define BAND_END 44  // the HUD's last line (black under it)
#define HEADER 8     // halfwords before a picture's pixels

// draw_kirby_lives' digits: two 18 x 30 pictures (rows of 20) at x 34, 52;
// their figures are on lines 1-28.
#define DIGIT_W 18
#define DIGIT_H 30
#define DIGIT_STRIDE 20
#define FIGURE_TOP 1
#define FIGURE_H 28
#define SMALL_W 14  // a figure at 4/5 size
#define SMALL_H 22
#define MIDDLE 52   // the box's middle (between the digits)

// Each theme's lives box as its picture has it: its columns and lines (edge
// included), how many of its last lines are its bottom edge, the lines inside
// it, and the HUD band behind it: each line's color at a column beside the
// box, or (theme 2) checks 20 wide, their two colors at columns 27 and 77.
typedef struct {
    s32 x0, x1, y0, y1;
    s32 edge;        // bottom edge lines, moved up with it
    s32 inside_top;  // the first line inside
    s32 inside_end;  // lines of edge under the inside
    s32 band;        // column, or -1: the checks
} Box;
static const Box kBoxes[THEMES] = {
    {30, 73, 4, 41, 4, 5, 1, 29},
    {29, 76, 6, 40, 3, 8, 2, 27},
    {22, 74, 3, 42, 5, 7, 4, -1},
    {26, 75, 3, 42, 5, 7, 4, 24},
    {28, 75, 4, 41, 3, 7, 3, 26},
};
#define BOX_BOTTOM 32  // the shorter box's last line

// The shards: diamonds 7.7 x 9.4 at MIDDLE and 12 either side, line 39.3
// their middle, drawn at SAMPLES x SAMPLES a pixel.
#define SHARD_W 7.7f
#define SHARD_H 9.4f
#define SHARD_STEP 12
#define SHARD_Y 39.3f
#define OUTLINE_W 0.9f
#define SAMPLES 6

typedef struct {
    f32 c[3];
} Rgb;
#define RGB(r, g, b) {{(r) / 255.0f, (g) / 255.0f, (b) / 255.0f}}
// The shards' purples; one not taken: its outline, the inside at EMPTY_TINT.
static const Rgb kOutline = RGB(72, 24, 128), kLit = RGB(200, 156, 255), kUpper = RGB(164, 108, 244), kLower = RGB(140, 84, 220),
                 kShade = RGB(108, 56, 188), kGlint = RGB(244, 232, 255), kEmpty = RGB(124, 72, 196);
#define EMPTY_TINT 0.22f

static f32 channel(u16 px, s32 i) { return (f32)((px >> (11 - 5 * i)) & 31) / 31.0f; }
static u16 pixel(const f32* c, u16 alpha) {
    u16 px = alpha & 1;
    s32 i;
    for (i = 0; i < 3; i++) {
        const f32 v = c[i] < 0.0f ? 0.0f : c[i] > 1.0f ? 1.0f : c[i];
        px |= (u16)((s32)(v * 31.0f + 0.5f) << (11 - 5 * i));
    }
    return px;
}

// ---------------------------------------------------------------- the theme's pictures

static u16 hud[HEADER + HUD_W * HUD_H] __attribute__((aligned(16)));  // before anything is drawn on it
static u16 digits[10][HEADER + DIGIT_STRIDE * DIGIT_H] __attribute__((aligned(16)));
static s32 loaded = -1;  // the theme they are of

static s32 load_image(u32 id, void* to, u32 size) {
    const u32* const bank = D_800D0184[id >> 16];
    const u32* const offsets = bank != 0 ? (const u32*)bank[2] : 0;
    const u32 n = id & 0xFFFF;
    if (offsets == 0 || offsets[n + 1] - offsets[n] < size) return 0;
    dma_read(bank[3] + offsets[n], to, size);
    return 1;
}
static s32 load(s32 theme) {
    s32 d;
    if (theme < 0 || theme >= THEMES) return 0;
    if (loaded == theme) return 1;
    loaded = -1;
    if (!load_image(D_800D52FC[theme], hud, sizeof(hud))) return 0;
    for (d = 0; d < 10; d++) {
        if (!load_image(D_800D5460[theme * 10 + d], digits[d], sizeof(digits[d]))) return 0;
    }
    loaded = theme;
    return 1;
}

// ---------------------------------------------------------------- drawing

static u16 hud_px(s32 x, s32 y) { return hud[HEADER + y * HUD_W + x]; }
// The HUD band behind the lives box.
static u16 band(const Box* b, s32 x, s32 y) {
    return hud_px(b->band >= 0 ? b->band : (x + 15) % 20 < 10 ? 27 : 77, y);
}
// The box shortened to end at BOX_BOTTOM: its lines as they are down to its
// bottom edge, the edge moved up (the band showing round it is the band of
// its new lines), and the band under it.
static u16 shorter_box(const Box* b, s32 x, s32 y) {
    const s32 from = b->y1 - (BOX_BOTTOM - y);
    u16 px;
    if (y <= BOX_BOTTOM - b->edge || y > b->y1) return hud_px(x, y);
    if (y > BOX_BOTTOM) return band(b, x, y);
    px = hud_px(x, from);
    return px == band(b, x, from) ? band(b, x, y) : px;
}

// Digit `d` at SMALL_W x SMALL_H with its top left at (x0, y0): each pixel the
// mean, by area, of the figure's under it.
static void draw_digit(s32 d, s32 x0, s32 y0) {
    const f32 kx = (f32)DIGIT_W / SMALL_W, ky = (f32)FIGURE_H / SMALL_H;
    const u16* const pic = &digits[d][HEADER];
    s32 x, y, i;
    for (y = 0; y < SMALL_H; y++) {
        const f32 top = y * ky, bottom = (y + 1) * ky;
        for (x = 0; x < SMALL_W; x++) {
            const f32 left = x * kx, right = (x + 1) * kx;
            f32 sum[3] = {0.0f, 0.0f, 0.0f}, area = 0.0f;
            s32 sx, sy;
            for (sy = (s32)top; (f32)sy < bottom; sy++) {
                const f32 wy = MIN(bottom, sy + 1.0f) - MAX(top, (f32)sy);
                for (sx = (s32)left; (f32)sx < right; sx++) {
                    const f32 w = (MIN(right, sx + 1.0f) - MAX(left, (f32)sx)) * wy;
                    const u16 px = pic[(sy + FIGURE_TOP) * DIGIT_STRIDE + sx];
                    for (i = 0; i < 3; i++) sum[i] += channel(px, i) * w;
                    area += w;
                }
            }
            for (i = 0; i < 3; i++) sum[i] /= area;
            D_800ED510[(y0 + y) * HUD_W + x0 + x] = pixel(sum, pic[0]);
        }
    }
}

// A shard w x SHARD_H with its middle at (mx, SHARD_Y), over what is there.
static void draw_shard(f32 mx, f32 w, s32 taken) {
    const f32 rx = w * 0.5f, ry = SHARD_H * 0.5f, small = MIN(rx, ry);
    const f32 gx = mx - 0.32f * rx, gy = SHARD_Y - 0.42f * ry;  // the glint
    s32 x, y, i, sx, sy;
    for (y = (s32)(SHARD_Y - ry); y <= (s32)(SHARD_Y + ry) && y <= BAND_END; y++) {
        for (x = (s32)(mx - rx); x <= (s32)(mx + rx); x++) {
            u16* const px = &D_800ED510[y * HUD_W + x];
            f32 sum[3] = {0.0f, 0.0f, 0.0f}, weight = 0.0f, a;
            for (sy = 0; sy < SAMPLES; sy++) {
                for (sx = 0; sx < SAMPLES; sx++) {
                    const f32 dx = x + (sx + 0.5f) / SAMPLES, dy = y + (sy + 0.5f) / SAMPLES;
                    const f32 d = ABS(dx - mx) / rx + ABS(dy - SHARD_Y) / ry;
                    const Rgb* c = &kEmpty;
                    f32 part = 1.0f;
                    s32 edge;
                    if (d > 1.0f) continue;
                    edge = (1.0f - d) * small < OUTLINE_W;
                    if (!taken) {
                        if (!edge) part = EMPTY_TINT;
                    } else if (edge) {
                        c = &kOutline;
                    } else if ((dx - gx) * (dx - gx) + (dy - gy) * (dy - gy) < 0.55f) {
                        c = &kGlint;
                    } else if (dy < SHARD_Y) {
                        c = dx < mx ? &kLit : &kUpper;
                    } else {
                        c = dx < mx ? &kLower : &kShade;
                    }
                    for (i = 0; i < 3; i++) sum[i] += c->c[i] * part;
                    weight += part;
                }
            }
            if (weight <= 0.0f) continue;
            a = weight / (SAMPLES * SAMPLES);
            for (i = 0; i < 3; i++) {
                const f32 under = channel(*px, i);
                sum[i] = under + (sum[i] / weight - under) * a;
            }
            *px = pixel(sum, *px);
        }
    }
}

// The box shortened, the lives in it, the shards under it.
static s32 compose(u32 bits) {
    const s32 theme = (s32)saveHUDTheme;
    const Box* b;
    s32 x, y, i, count, y0, inside;
    f32 w;
    if (!load(theme)) return 0;
    b = &kBoxes[theme];
    for (y = b->y0; y <= BAND_END; y++) {
        for (x = b->x0; x <= b->x1; x++) D_800ED510[y * HUD_W + x] = shorter_box(b, x, y);
    }
    // The count as draw_kirby_lives has it, in the middle of the box's inside.
    count = D_800D6E88 - 1;
    count = count < 0 ? 0 : count > 99 ? 99 : count;
    inside = BOX_BOTTOM - b->inside_end + 1 - b->inside_top;
    y0 = b->inside_top + (inside > SMALL_H ? (inside - SMALL_H) / 2 : 0);
    draw_digit(count / 10, MIDDLE - SMALL_W, y0);
    draw_digit(count % 10, MIDDLE, y0);
    // Widescreen stretches the HUD picture by the widening, so the shards are
    // drawn that much narrower and keep their shape.
    w = halberd_widescreen_factor();
    w = SHARD_W / (w > 1.0f ? w : 1.0f);
    for (i = 0; i < 3; i++) draw_shard((f32)(MIDDLE + SHARD_STEP * (i - 1)), w, (bits >> i & 1) != 0);
    return 1;
}

// The box as the theme's picture has it.
static void restore_box(void) {
    const s32 theme = (s32)saveHUDTheme;
    const Box* b;
    s32 x, y;
    if (!load(theme)) return;
    b = &kBoxes[theme];
    for (y = b->y0; y <= BAND_END; y++) {
        for (x = b->x0; x <= b->x1; x++) D_800ED510[y * HUD_W + x] = hud_px(x, y);
    }
}

// The level's shard bits, or -1 if it has none (a boss, Dark Star, not in a level).
static s32 level_shards(void) {
    if (gGameState != IN_LEVEL || D_800BE500 >= WORLDS_WITH_SHARDS) return -1;
    if (D_800BE504 + 1 >= D_800BE560[D_800BE500]) return -1;
    return D_800D6BC8[D_800BE500][D_800BE504] & 7;
}

// draw_kirby_lives (each HUD frame, func_800BDD08): the game's digits when the
// count changed, then the tracker over them.
static s32 bits, drawn;
HOOK("draw_kirby_lives") void on_lives(void) {
    bits = halberd_mod_on() && recomp_get_config_u32("crystal_tracker") != 0 ? level_shards() : -1;
    if (bits >= 0 || !drawn) return;
    restore_box();              // the game's own box
    D_800D6EA0 = ~D_800D6E88;   // and digits again
    drawn = 0;
}
HOOK_RETURN("draw_kirby_lives") void after_lives(void) {
    if (bits >= 0) drawn = compose((u32)bits);
}
