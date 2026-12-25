// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// HUD Tweaks, a mod HALBERD comes with: whether the HUD is shown, how large and
// where, and the level's crystal shards on it (crystals.inc). Its style is the
// game's own setting (HALBERD's game_audio.cpp, as Stereo / Mono is).
//
// The game shows a level in lines 10 to 182 of its 240 and the HUD under it,
// where it draws nothing else. With the HUD smaller, elsewhere or gone, the
// level goes on down to line 230: its cameras' viewports get those 48 lines
// more, and their projections are moved up in them by as much, so that all that
// was on the screen stays where it was, at the same size. The game's 2D effects
// are placed with the same two (func_8009E8F4) and go along.
//
// The HUD is one 320 x 48 picture (D_800ED510), which the game copies to line
// 182. In its place this draws it as a flat model over the picture: that can be
// any size, and as far left and right as a wide picture goes. Co-Op's HUD with a
// part for each player (HUD Layout) is a longer picture, drawn the same way.

#include "halberd_mod.h"

typedef u32 Gfx[2];
typedef struct {
    s16 scale[4], trans[4];  // the last of each: nothing's; OURS here
} Viewport;
typedef struct {
    u32 next, gobj;
    Viewport viewport;  // 0x08
    u32 matrix;         // 0x18
    u16 normalize, pad;
    f32 fovy;           // 0x20
} Camera;
typedef struct {
    u32 number, other[14];
    Camera* camera;  // 0x3C
    u32 more[3];
    u8* picture;     // 0x4C, a SPObj
} GObj;
#define FLAGS(sprite) ((sprite)[0x13])
#define NOT_DRAWN 8

extern GObj* omCurrentCamera;
extern GObj* D_800D799C;  // the level's camera
extern u32* gDisplayListHeads[];

extern u32 gGameState;
extern u16 D_800ED510[];  // the HUD, RGBA5551

#include "crystals.inc"

#define BOSS_BATTLES 33

// In lines of the game's picture.
#define TOP 10
#define LEVEL_END 182
#define END 230
#define LEVEL_HALF ((LEVEL_END - TOP) / 2)
#define HALF ((END - TOP) / 2)
#define OURS 0x4855

static GObj* hud_object;
static s32 paused, drawn_now, moved;  // (paused: this update and the next)

static void draw_hud(s32 pass);
// The options, or how the HUD is without them (Co-Op's Side by Side is drawn
// here with this mod off too).
#define BOTTOM_MIDDLE 1
static s32 shown(void) { return !halberd_mod_on() || recomp_get_config_u32("show") != 0; }
static s32 spans(void) { return halberd_mod_on() && recomp_get_config_u32("span") != 0; }
static u32 place(void) { return halberd_mod_on() ? recomp_get_config_u32("position") : BOTTOM_MIDDLE; }
static f32 size_of(void) { return halberd_mod_on() ? (f32)recomp_get_config_double("size") / 100.0f : 1.0f; }

static s32 changed(void) {
    if (hud_object == 0 || (gGameState != IN_LEVEL && gGameState != BOSS_BATTLES)) return 0;
    return !shown() || halberd_hud_width() != 0 || place() >= 3 || size_of() < 1.0f || (spans() && halberd_widescreen_factor() > 1.0f);
}

// The HUD is there from func_800BCEEC on. The pause menu (func_800BCA5C) and
// the fade to it are over the level only: they go on to the end of the picture,
// and the HUD stays over both. (A HUD that is off comes with the menu.)
extern u32 D_800E9AA0[];
extern u32 utilRectBoundLry;
static s32 pause_fade;
HOOK("func_800BCEEC") void on_hud(GObj* gobj) { hud_object = gobj; }
HOOK("func_800BE098") void on_new_hud(void) { hud_object = 0, paused = 0, pause_fade = 0; }
HOOK("draw_pause_bg") void on_pause(GObj* gobj) {
    if (D_800E9AA0[gobj->number] != 0) paused = 2;
}
HOOK_RETURN("draw_pause_bg") void after_pause(void) {
    u32* const last = gDisplayListHeads[0] - 2;  // (its rectangle)
    if (paused == 2 && changed() && last[0] >> 24 == 0xF6 && (last[0] & 0xFFF) == LEVEL_END * 4) last[0] += (END - LEVEL_END) * 4;
}
HOOK("utilSetRectColorFullScreen") void on_other_fade(void) { pause_fade = 0; }
HOOK_RETURN("utilSetRectBoundsAndColor") void after_fade_set(void) {
    pause_fade = utilRectBoundLry == LEVEL_END && changed();
    if (pause_fade) utilRectBoundLry = END;
}
HOOK_RETURN("utilDrawRectGfx") void after_fade(void) {
    if (pause_fade && changed() && shown()) draw_hud(1);  // (see-through things' pass, as the fade is)
}

// ---------------------------------------------------------------- the level

HOOK("func_80007C00") void on_viewport(Viewport* v) { v->scale[3] = 0; }

static void fit(Viewport* v) {
    const s32 ours = v->scale[3] == OURS, more = changed();
    if (v->scale[0] != 600 || v->trans[0] != 640 || ours == more) return;
    if (!ours && (v->scale[1] != LEVEL_HALF * 4 || v->trans[1] != (TOP + LEVEL_HALF) * 4)) return;
    v->scale[1] = (more ? HALF : LEVEL_HALF) * 4;
    v->trans[1] = (TOP + (more ? HALF : LEVEL_HALF)) * 4;
    v->scale[3] = more ? OURS : 0;
}
static s32 is_ours(const Camera* c) { return c->viewport.scale[3] == OURS; }

HOOK("renderInitCamera") void on_camera(u32* list, Camera* c) { fit(&c->viewport); }
HOOK("func_8001663C") void on_camera_again(u32* list, Camera* c) { fit(&c->viewport); }

HOOK("func_800171E0") void on_projection(u32* list, Camera* c) { moved = is_ours(c); }
HOOK_RETURN("func_800171E0") void after_projection(void) { moved = 0; }
HOOK("func_8009E8F4") void on_effects(void) { moved = is_ours(omCurrentCamera->camera); }
HOOK_RETURN("func_8009E8F4") void after_effects(void) { moved = 0; }

static f32 (*projection)[4];
static void move(void) {
    s32 i;
    if (!moved || projection == 0) return;
    for (i = 0; i < 4; i++) {
        projection[i][1] = (projection[i][1] * LEVEL_HALF + projection[i][3] * (HALF - LEVEL_HALF)) / HALF;
    }
}
HOOK("HS64_PerspectiveF") void on_perspective(f32 (*m)[4]) { projection = m; }
HOOK_RETURN("HS64_PerspectiveF") void after_perspective(void) { move(); }
HOOK("func_8001B28C") void on_perspective_b(f32 (*m)[4]) { projection = m; }
HOOK_RETURN("func_8001B28C") void after_perspective_b(void) { move(); }

// The pictures behind a level (its sky) end where it does: width, height, the
// first column and line, the last. (Set before they are drawn: in widescreen
// and between frames HALBERD draws them, and has read it by then.)
extern f32 D_8012BB98[][6];
static u32 skies;  // by their number
HOOK("func_80100790") void on_sky(GObj* gobj) {
    if (gobj->number < 32) skies |= 1u << gobj->number;
}

HOOK("func_80000510") void on_update(void) {
    s32 i;
    paused -= paused > 0;
    for (i = 0; i < 32; i++) {
        f32* const frame = D_8012BB98[i];
        if ((skies >> i & 1) != 0 && frame[1] == LEVEL_END - TOP) frame[5] = changed() ? END : LEVEL_END;
    }
}

// The planes over and under what is seen, outside of which the game leaves out
// parts of the level.
static f32 fovy;
HOOK("func_801121E0") void on_planes(void) {
    Camera* const c = D_800D799C->camera;
    fovy = 0.0f;
    if (!is_ours(c)) return;
    fovy = c->fovy;
    c->fovy = fovy * (END - TOP - LEVEL_HALF) / LEVEL_HALF;
}
HOOK_RETURN("func_801121E0") void after_planes(void) {
    if (fovy != 0.0f) D_800D799C->camera->fovy = fovy;
}

// ---------------------------------------------------------------- the HUD

// What of its picture is seen: columns and lines.
#define LEFT 10
#define RIGHT 310
#define FIRST 2
#define LINES 42
#define UNIT 32  // of the model, a pixel

typedef struct {
    s16 x, y, z, flag, s, t;
    u32 color;
} Vertex;

static void put(s32* m, s32 i, s32 j, f32 value) {
    const s32 v = (s32)(value * 65536.0f);
    s16* const whole = (s16*)m + i * 4 + j;
    whole[0] = (s16)(v >> 16);
    whole[16] = (s16)v;
}

static u32* cmd(u32* g, u32 a, u32 b) {
    g[0] = a, g[1] = b;
    return g + 2;
}

// What is drawn with, above the 4 MB the game knows of: its own memory for a
// frame's drawing has little to spare in the Boss Battles. A HUD each time, as
// the frames before may still be drawn.
#define OWN_MEMORY 0x80700000
#define OWN_SIZE 0x4000
#define OWN_HUDS 8
static u32 huds;

static void draw_hud(s32 pass) {
    // Its place: the middle of the picture is 0, a wide one's sides further off.
    const u32 position = place(), long_one = halberd_hud_width();
    const f32 wide = halberd_widescreen_factor(), all = (RIGHT - LEFT) * (wide > 1.0f ? wide : 1.0f);
    // Its picture: the game's, or Co-Op's long one, which keeps its shape and is
    // as large as the picture has room for.
    const u16* const from_picture = long_one != 0 ? halberd_hud_picture() : D_800ED510;
    const u32 row = long_one != 0 ? 1024 : 320;
    const s32 end = long_one != 0 ? (s32)long_one - 10 : RIGHT;
    const f32 fit = long_one != 0 && end - LEFT > all ? all / (end - LEFT) : 1.0f;
    // Span Width: it keeps its shape, and its first and last column go on to the sides.
    const s32 span = spans();
    const f32 size = size_of() * fit, h = LINES * size, w = (span || long_one != 0 ? end - LEFT : all) * size;
    const f32 left = position % 3 == 0 ? -all / 2 : position % 3 == 1 ? -w / 2 : all / 2 - w;
    const f32 cut = halberd_picture_cut(), top = position < 3 ? HALF - cut - h : cut - HALF;
#define STRIP 4  // lines of the picture at a time, with one more on either side for the filter
#define STRIPS ((LINES + STRIP - 1) / STRIP)
#define PART 300  // and columns
    const s32 parts = (end - 1 - LEFT + PART - 1) / PART;
    s32* const m = (s32*)(OWN_MEMORY + huds++ % OWN_HUDS * OWN_SIZE);  // (128 bytes; four parts: 10904 in all)
    Viewport* const view = (Viewport*)(m + 32);
    Vertex* const v = (Vertex*)(view + 1);
    u32* const list = (u32*)(v + parts * STRIPS * 8);
    u32* g = list;
    s32 i, k, n;
    for (i = 0; i < 32; i++) m[i] = 0;
    // (Numbers that keep their size in the matrix's 16 bits after the point.)
    put(m, 0, 0, 4096.0f / ((RIGHT - LEFT) / 2 * UNIT));
    put(m, 1, 1, -4096.0f / (HALF * UNIT));
    put(m, 3, 3, 4096.0f);
    for (i = 0; i < 4; i++) put(m + 16, i, i, 1.0f);
    view->scale[0] = 600, view->scale[1] = HALF * 4, view->scale[2] = 511, view->scale[3] = 0;
    view->trans[0] = 640, view->trans[1] = (TOP + HALF) * 4, view->trans[2] = 511, view->trans[3] = 0;

    g = cmd(g, 0xE7000000, 0);
    g = cmd(g, 0xED000000 | (LEFT * 4) << 12 | TOP * 4, (RIGHT * 4) << 12 | END * 4);  // scissor
    g = cmd(g, 0xDC080008, (u32)view);
    g = cmd(g, 0xDA380007, (u32)m);         // projection
    g = cmd(g, 0xDA380003, (u32)(m + 16));  // model
    g = cmd(g, 0xD9000000, 0);              // no depth, light or culling
    g = cmd(g, 0xD7000002, 0xFFFFFFFF);     // texture on
    g = cmd(g, 0xE3000A01, 0);              // one cycle
    g = cmd(g, 0xE3000C00, 0x00080000);     // perspective
    g = cmd(g, 0xE3000D01, 0);
    g = cmd(g, 0xE3000F00, 0);
    g = cmd(g, 0xE3001001, 0);
    g = cmd(g, 0xE3001201, 0x00002000);     // filtered
    g = cmd(g, 0xE3001402, 0x00000C00);
    g = cmd(g, 0xE2001E01, 0);
    g = cmd(g, 0xE200001C, 0x0F0A4000);     // opaque
    g = cmd(g, 0xFCFFFFFF, 0xFFFCF279);     // the texture as it is
    for (n = 0; n < parts; n++) {
        const s32 first = LEFT + n * PART, last = MIN(first + PART, end - 1);
        const f32 scale = w / (end - 1 - LEFT), x0 = left + (first - LEFT) * scale, x1 = left + (last - LEFT) * scale;
        const f32 across[4] = {-all / 2, x0, x1, all / 2};
        for (k = 0; k < STRIPS; k++) {
            const s32 done = k * STRIP, more = MIN(STRIP, LINES - done), from = FIRST + done, lines = from - 1, columns = first - 2;
            const u32 at = columns * 4 << 12 | lines * 4, to = MIN(columns + 303, 1023) * 4 << 12 | (lines + STRIP + 1) * 4;
            Vertex* const corners = &v[(n * STRIPS + k) * 8];
            for (i = 0; i < 8; i++) {
                Vertex* const c = &corners[i];
                c->x = (s16)(across[i & 3] * UNIT);
                c->y = (s16)((top + (done + (i >> 2) * more) * size) * UNIT);
                c->z = 0, c->flag = 0;
                c->s = ((i & 3) < 2 ? first : last) * 32;
                c->t = (from + (i >> 2) * more) * 32;
                c->color = 0xFFFFFFFF;
            }
            g = cmd(g, 0xE7000000, 0);
            g = cmd(g, 0xFD100000 | (row - 1), (u32)from_picture);
            g = cmd(g, 0xF5100000 | 76 << 9, 0x07000000);
            g = cmd(g, 0xE6000000, 0);
            g = cmd(g, 0xF4000000 | at, 0x07000000 | to);
            g = cmd(g, 0xE7000000, 0);
            g = cmd(g, 0xF5100000 | 76 << 9, 0x00080200);
            g = cmd(g, 0xF2000000 | at, to);
            g = cmd(g, 0x01008010, (u32)corners);
            if (span && n == 0) g = cmd(g, 0x06000208, 0x00020A08);
            g = cmd(g, 0x0602040A, 0x00040C0A);
            if (span && n == parts - 1) g = cmd(g, 0x0604060C, 0x00060E0C);
        }
    }
    g = cmd(g, 0xE7000000, 0);
    g = cmd(g, 0xD9000000, 0x00200405);  // depth, shade, culling, as models have them
    if (pass == 1) g = cmd(g, 0xE200001C, 0x005049D8);  // (as the fade leaves it)
    cmd(g, 0xDF000000, 0);
    gDisplayListHeads[pass] = cmd(gDisplayListHeads[pass], 0xDE000000, (u32)list);
}

// The camera of the 2D pictures, and the HUD among them.
static u8* hidden;
HOOK("func_800ADD14") void on_pictures(GObj* camera) {
    fit(&camera->camera->viewport);
    drawn_now = 0;
}
HOOK("func_800AD1A0") void on_picture(GObj* gobj) {
    hidden = 0;
    if (gobj != hud_object || gobj->picture == 0 || !changed()) return;
    drawn_now = (FLAGS(gobj->picture) & NOT_DRAWN) == 0 && (paused || shown());
    if ((FLAGS(gobj->picture) & NOT_DRAWN) != 0) return;
    hidden = gobj->picture;
    FLAGS(hidden) |= NOT_DRAWN;
}
HOOK_RETURN("func_800AD1A0") void after_picture(void) {
    if (hidden != 0) FLAGS(hidden) &= ~NOT_DRAWN;
    hidden = 0;
}
HOOK_RETURN("func_800ADD14") void after_pictures(void) {
    if (drawn_now) draw_hud(0);
    drawn_now = 0;
}
