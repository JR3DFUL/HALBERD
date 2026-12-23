// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Kirby's faces for other colours, and with whole eyes
// (KirbyLook::whole_eyes).
//
// A face is a 4-bit picture, 32 (levels, minigames) or 64 (cutscenes) pixels
// square, with the body's palette: 5 the skin, 1 black, 4, 10 and 12 the eyes'
// light, 7 and 13 their blue, 3, 9 and 11 their rim, 14 and 15 the skin darkened,
// 2, 6 and 8 the cheeks, 8 their edge.

#ifndef HALBERD_KIRBY_FACE_H
#define HALBERD_KIRBY_FACE_H

// Each pixel `j` around `at` (with int x, y; `size`).
#define KIRBY_FACE_AROUND(at, j)                                            \
    for (y = (at) / size - 1; y <= (at) / size + 1; y++)                    \
        for (x = (at) % size - 1; x <= (at) % size + 1; x++)                \
            if (y >= 0 && y < size && x >= 0 && x < size && ((j) = y * size + x) != (at))

static inline int kirby_face_px(const unsigned char* face, int i) {
    return (face[i >> 1] >> ((i & 1) != 0 ? 0 : 4)) & 15;
}

enum { kKirbyFace, kKirbyEye, kKirbyEyeRim };  // what a pixel is part of

// `part`, a byte a pixel: which are its eyes', their black and light too. 0
// for anything but a face with its eyes open.
static inline int kirby_find_eyes(const unsigned char* face, int size, unsigned char* part) {
    static short open[64 * 64];
    const unsigned eye = 1u << 1 | 1u << 4 | 1u << 7 | 1u << 10 | 1u << 12 | 1u << 13;
    const int n = size * size;
    int count[16];
    int i, x, y, iris, eyes = 0;
    for (i = 0; i < 16; i++) count[i] = 0;
    for (i = 0; i < n; i++) {
        count[kirby_face_px(face, i)]++;
        part[i] = kKirbyFace;
    }
    iris = count[7] + count[13];
    if (100 * (count[0] + count[5]) < 45 * n || 100 * iris < n || 100 * count[4] < n || 4 * (iris + count[4]) > n) return 0;
    // Each eye: from its blue on through its black and its light.
    for (i = 0; i < n; i++) {
        int left = 0;
        const int px = kirby_face_px(face, i);
        if ((px != 7 && px != 13) || part[i] != kKirbyFace) continue;
        eyes++;
        part[i] = kKirbyEye;
        open[left++] = (short)i;
        while (left > 0) {
            const int at = open[--left];
            int j;
            KIRBY_FACE_AROUND(at, j) {
                if (part[j] != kKirbyFace || (eye >> kirby_face_px(face, j) & 1) == 0) continue;
                part[j] = kKirbyEye;
                open[left++] = (short)j;
            }
        }
    }
    return eyes == 2;
}

// The game softens the edges of the eyes and the mouth with the cheeks' edge
// (8), which only shows once the cheeks are not much like the skin: those become
// the skin a little darker (15). 0, and nothing changed, for anything but a face.
static inline int kirby_face_edges(unsigned char* face, int size) {
    const int n = size * size, reach = size / 32;
    int count[16];
    int i, x, y, changed = 0;
    for (i = 0; i < 16; i++) count[i] = 0;
    for (i = 0; i < n; i++) count[kirby_face_px(face, i)]++;
    if (100 * (count[0] + count[5]) < 45 * n || count[1] == 0 || count[2] == 0 || count[8] == 0) return 0;
    for (i = 0; i < n; i++) {
        int cheek = 0;
        if (kirby_face_px(face, i) != 8) continue;
        for (y = i / size - reach; y <= i / size + reach; y++) {
            for (x = i % size - reach; x <= i % size + reach; x++) {
                int px;
                if (y < 0 || y >= size || x < 0 || x >= size) continue;
                px = kirby_face_px(face, y * size + x);
                if (px == 2 || px == 6) cheek = 1;
            }
        }
        if (cheek) continue;
        face[i >> 1] |= (unsigned char)((i & 1) != 0 ? 0x0F : 0xF0);
        changed++;
    }
    return changed;
}

// Each eye of `face` made whole, black and rim too: the inside colour 13, its
// light 4, its edge 7. 0, and nothing changed, for anything but a face with
// its eyes open.
static inline int kirby_whole_eyes(unsigned char* face, int size) {
    static unsigned char part[64 * 64], to[64 * 64];
    const unsigned rim = 1u << 3 | 1u << 9 | 1u << 11;
    const int n = size * size;
    int i, x, y;
    if (!kirby_find_eyes(face, size, part)) return 0;
    // Their rim, a step around it; and what is left of the lashes' blur.
    for (i = 0; i < n; i++) to[i] = (unsigned char)kirby_face_px(face, i);
    for (i = 0; i < n; i++) {
        int j;
        if (part[i] != kKirbyEye) continue;
        if (to[i] != 4) to[i] = 13;
        KIRBY_FACE_AROUND(i, j) {
            if (part[j] == kKirbyFace && (rim >> kirby_face_px(face, j) & 1) != 0) part[j] = kKirbyEyeRim;
        }
    }
    for (i = 0; i < n; i++) {
        int j;
        if (part[i] == kKirbyEyeRim) to[i] = 13;
        if (part[i] == kKirbyFace) continue;
        KIRBY_FACE_AROUND(i, j) {
            const int px = kirby_face_px(face, j);
            if (part[j] == kKirbyFace && (px == 14 || px == 15)) to[j] = px == 14 ? 7 : 5;
        }
    }
    for (i = 0; i < n; i += 2) face[i >> 1] = (unsigned char)(to[i] << 4 | to[i + 1]);
    return 1;
}

#endif
