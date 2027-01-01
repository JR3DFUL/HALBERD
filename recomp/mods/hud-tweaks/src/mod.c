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
static u32 skies;  // the level's, by their number
static s32 paused, drawn_now, moved, new_hud;  // (paused: this update and the next)

static void draw_hud(s32 pass);
// What of its picture is seen: columns and lines.
#define LEFT 10
#define RIGHT 310
#define FIRST 2
#define LINES 42

// How the HUD is in this update, from the options; without them (this mod off)
// it is the game's, but for Co-Op's long one, which is always drawn here.
#define BOTTOM_MIDDLE 1
static struct {
    s32 changed;            // it is drawn here
    s32 shown, span, sharp;
    u32 position, row;      // row: its picture's, in pixels
    const u16* picture;
    s32 end;                // the column after its last
    f32 fit;                // as large as there is room for: on the way there while its picture changes
    f32 size, all, w, h, left, top;  // in the picture, whose middle is 0
    s32 from, to;           // the lines the level is seen in: all that the HUD does not cover from side to side
} look = {.fit = 1.0f};

static void lay_out(void) {
    const s32 on = halberd_mod_on();
    const u32 long_one = halberd_hud_width();
    const f32 wide = halberd_widescreen_factor(), cut = halberd_picture_cut();
    f32 fit = 1.0f, pixel;
    s32 over = 2;  // lines of the level behind the HUD's edge
    look.shown = !on || recomp_get_config_u32("show") != 0;
    look.span = !on || recomp_get_config_u32("span") != 0;
    look.position = on ? recomp_get_config_u32("position") : BOTTOM_MIDDLE;
    look.size = on ? (f32)recomp_get_config_double("size") / 100.0f : 1.0f;
    look.changed = hud_object != 0 && (gGameState == IN_LEVEL || gGameState == BOSS_BATTLES) &&
                  (long_one != 0 || (on && (!look.shown || look.position >= 3 || look.size < 1.0f || (look.span && wide > 1.0f))));
    look.from = TOP, look.to = END;
    if (!look.changed) {
        look.fit = 1.0f;
        return;
    }
    // Its picture: the game's, or Co-Op's long one, which keeps its shape.
    look.picture = long_one != 0 ? halberd_hud_picture() : D_800ED510;
    look.row = long_one != 0 ? 1024 : 320;
    look.end = long_one != 0 ? (s32)long_one - 10 : RIGHT;
    look.all = (RIGHT - LEFT) * (wide > 1.0f ? wide : 1.0f);
    if (long_one != 0 && look.end - LEFT > look.all) fit = look.all / (look.end - LEFT);
    if (new_hud || (look.fit - fit < 0.004f && fit - look.fit < 0.004f)) look.fit = fit;
    else look.fit += (fit - look.fit) * 0.25f, over = 10;  // (a frame can be drawn between two of these)
    new_hud = 0;
    look.size *= look.fit;
    // Span Width: it keeps its shape, and its first and last column go on to the sides.
    look.w = (look.span || long_one != 0 ? look.end - LEFT : look.all) * look.size, look.h = LINES * look.size;
    look.left = look.position % 3 == 0 ? -look.all / 2 : look.position % 3 == 1 ? -look.w / 2 : look.all / 2 - look.w;
    look.top = look.position < 3 ? HALF - cut - look.h : cut - HALF;
    // The game's own HUD is copied as it is, not smoothed, and so is this one where
    // its pixels are whole ones of the screen, or enough of them to look alike.
    pixel = look.size * halberd_picture_scale();
    look.sharp = pixel >= 3.0f || (pixel >= 0.99f && pixel - (s32)(pixel + 0.01f) < 0.01f);
    if (!look.shown || (hud_object->picture != 0 && (FLAGS(hud_object->picture) & NOT_DRAWN) != 0) || (!look.span && look.w < look.all - 0.5f)) return;
    if (look.position < 3) look.to = MIN(END, (s32)(TOP + HALF + look.top) + over);
    else look.from = MAX(TOP, (s32)(TOP + HALF + look.top + look.h) + 1 - over);
}

// The HUD is there from func_800BCEEC on. The pause menu (func_800BCA5C) and
// the fade to it are over the level only: they go on to the end of the picture,
// and the HUD stays over both. (A HUD that is off comes with the menu.)
extern u32 D_800E9AA0[];
extern u32 utilRectBoundLry;
static s32 pause_fade;
HOOK("func_800BCEEC") void on_hud(GObj* gobj) { hud_object = gobj, new_hud = 1, lay_out(); }
HOOK("func_800BE098") void on_new_hud(void) { hud_object = 0, paused = 0, pause_fade = 0, lay_out(); }
// A level's run is over: its HUD and sky are gone with it. (The game still says
// it is in a level while the cutscene after a boss plays.)
HOOK_RETURN("func_800F6AD4") void after_level(void) { hud_object = 0, skies = 0, lay_out(); }
HOOK("draw_pause_bg") void on_pause(GObj* gobj) {
    if (D_800E9AA0[gobj->number] != 0) paused = 2;
}
HOOK_RETURN("draw_pause_bg") void after_pause(void) {
    u32* const last = gDisplayListHeads[0] - 2;  // (its rectangle)
    if (paused == 2 && look.changed && last[0] >> 24 == 0xF6 && (last[0] & 0xFFF) == LEVEL_END * 4) last[0] += (END - LEVEL_END) * 4;
}
HOOK("utilSetRectColorFullScreen") void on_other_fade(void) { pause_fade = 0; }
HOOK_RETURN("utilSetRectBoundsAndColor") void after_fade_set(void) {
    pause_fade = utilRectBoundLry == LEVEL_END && look.changed;
    if (pause_fade) utilRectBoundLry = END;
}
HOOK_RETURN("utilDrawRectGfx") void after_fade(void) {
    if (pause_fade && look.changed && look.shown) draw_hud(1);  // (see-through things' pass, as the fade is)
}

// ---------------------------------------------------------------- the level

HOOK("func_80007C00") void on_viewport(Viewport* v) { v->scale[3] = 0; }

static void fit(Viewport* v) {
    const s32 ours = v->scale[3] == OURS;
    if (v->scale[0] != 600 || v->trans[0] != 640 || (!ours && !look.changed)) return;
    if (!ours && (v->scale[1] != LEVEL_HALF * 4 || v->trans[1] != (TOP + LEVEL_HALF) * 4)) return;
    v->scale[1] = look.changed ? (look.to - look.from) * 2 : LEVEL_HALF * 4;
    v->trans[1] = look.changed ? (look.from + look.to) * 2 : (TOP + LEVEL_HALF) * 4;
    v->scale[3] = look.changed ? OURS : 0;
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
    const f32 half = (look.to - look.from) / 2.0f, down = (look.from + look.to) / 2.0f - (TOP + LEVEL_HALF);
    if (!moved || projection == 0) return;
    for (i = 0; i < 4; i++) {
        projection[i][1] = (projection[i][1] * LEVEL_HALF + projection[i][3] * down) / half;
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
HOOK("func_80100790") void on_sky(GObj* gobj) {
    if (gobj->number < 32) skies |= 1u << gobj->number;
}

HOOK("func_80000510") void on_update(void) {
    s32 i;
    paused -= paused > 0;
    lay_out();
    for (i = 0; i < 32; i++) {
        f32* const frame = D_8012BB98[i];
        if ((skies >> i & 1) != 0 && frame[1] == LEVEL_END - TOP) frame[5] = look.changed ? look.to : LEVEL_END;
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
    c->fovy = fovy * MAX(LEVEL_HALF, look.to - (TOP + LEVEL_HALF)) / LEVEL_HALF;
}
HOOK_RETURN("func_801121E0") void after_planes(void) {
    if (fovy != 0.0f) D_800D799C->camera->fovy = fovy;
}

// ---------------------------------------------------------------- the HUD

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
    // The lines of the picture at a time: smoothed, with one more on either side.
    const s32 sharp = look.sharp, more = !sharp, strip = sharp ? 6 : 4, strips = (LINES + strip - 1) / strip;
    const s32 end = look.end, stop = sharp ? end : end - 1;  // (smoothed: from the first column to the last)
#define PART 300  // and columns
    const s32 parts = (stop - LEFT + PART - 1) / PART;
    s32* const m = (s32*)(OWN_MEMORY + huds++ % OWN_HUDS * OWN_SIZE);  // (128 bytes; four parts: 10904 in all)
    Viewport* const view = (Viewport*)(m + 32);
    Vertex* const v = (Vertex*)(view + 1);
    u32* const list = (u32*)(v + parts * strips * 8);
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
    g = cmd(g, 0xE3001201, sharp ? 0 : 0x00002000);  // filtered
    g = cmd(g, 0xE3001402, 0x00000C00);
    g = cmd(g, 0xE2001E01, 0);
    g = cmd(g, 0xE200001C, 0x0F0A4000);     // opaque
    g = cmd(g, 0xFCFFFFFF, 0xFFFCF279);     // the texture as it is
    for (n = 0; n < parts; n++) {
        const s32 first = LEFT + n * PART, last = MIN(first + PART, stop);
        const f32 scale = look.w / (stop - LEFT), x0 = look.left + (first - LEFT) * scale, x1 = look.left + (last - LEFT) * scale;
        const f32 across[4] = {-look.all / 2, x0, x1, look.all / 2};
        for (k = 0; k < strips; k++) {
            const s32 done = k * strip, lines = MIN(strip, LINES - done), from = FIRST + done, columns = first - 2;
            const u32 at = columns * 4 << 12 | (from - more) * 4, to = MIN(columns + 303, 1023) * 4 << 12 | (from + strip + more - 1) * 4;
            Vertex* const corners = &v[(n * strips + k) * 8];
            for (i = 0; i < 8; i++) {
                Vertex* const c = &corners[i];
                c->x = (s16)(across[i & 3] * UNIT);
                c->y = (s16)((look.top + (done + (i >> 2) * lines) * look.size) * UNIT);
                c->z = 0, c->flag = 0;
                c->s = (i & 3) < 2 ? first * 32 : last * 32 - (last == end);  // (not into the column after it)
                c->t = (from + (i >> 2) * lines) * 32;
                c->color = 0xFFFFFFFF;
            }
            g = cmd(g, 0xE7000000, 0);
            g = cmd(g, 0xFD100000 | (look.row - 1), (u32)look.picture);
            g = cmd(g, 0xF5100000 | 76 << 9, 0x07000000);
            g = cmd(g, 0xE6000000, 0);
            g = cmd(g, 0xF4000000 | at, 0x07000000 | to);
            g = cmd(g, 0xE7000000, 0);
            g = cmd(g, 0xF5100000 | 76 << 9, 0x00080200);
            g = cmd(g, 0xF2000000 | at, to);
            g = cmd(g, 0x01008010, (u32)corners);
            if (look.span && n == 0) g = cmd(g, 0x06000208, 0x00020A08);
            g = cmd(g, 0x0602040A, 0x00040C0A);
            if (look.span && n == parts - 1) g = cmd(g, 0x0604060C, 0x00060E0C);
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
    if (gobj != hud_object || gobj->picture == 0 || !look.changed) return;
    drawn_now = (FLAGS(gobj->picture) & NOT_DRAWN) == 0 && (paused || look.shown);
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
