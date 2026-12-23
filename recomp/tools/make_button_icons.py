#!/usr/bin/env python3
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# src/button_icons.png and .inc, the Controls page's pictures of keys and
# buttons, from Xelu's FREE Controller Prompts (public domain, CC0):
# https://thoseawesomeguys.com/prompts/
#
#   make_button_icons.py <the unpacked pack>
#
# .inc names them in the picture's order: "k<SDL scancode>", and for
# controllers a letter (x Xbox, n Nintendo, 3 4 5 PlayStation) with b<SDL
# button>, t<0 left, 1 right trigger> or s<0 left, 1 right stick>. "n64_..."
# are the N64 controller's, which the pack does not have: drawn here to go with
# the others, with the pack's letters.
import math
import pathlib
import sys

from PIL import Image, ImageDraw

CELL, COLUMNS = 96, 16
pack = pathlib.Path(sys.argv[1])
src = pathlib.Path(__file__).resolve().parent.parent / "src"

icons = []


def key(code, name):
    icons.append((f"k{code}", f"Keyboard & Mouse/Light/{name}_Key_Light.png"))


for i in range(26):
    key(4 + i, chr(65 + i))
for i in range(9):
    key(30 + i, i + 1)
key(39, 0)
for code, name in enumerate("Enter Esc Backspace Tab Space Minus Plus Bracket_Left Bracket_Right Slash".split(), 40):
    key(code, name)
for code, name in enumerate("Semicolon Quote Tilda Mark_Left Mark_Right Question Caps_Lock".split(), 51):
    key(code, name)
for i in range(12):
    key(58 + i, f"F{i + 1}")
for code, name in {70: "Print_Screen", 73: "Insert", 74: "Home", 75: "Page_Up", 76: "Del", 77: "End", 78: "Page_Down",
                   79: "Arrow_Right", 80: "Arrow_Left", 81: "Arrow_Down", 82: "Arrow_Up", 83: "Num_Lock",
                   85: "Asterisk", 87: "Plus_Tall", 88: "Enter_Tall", 224: "Ctrl", 225: "Shift", 226: "Alt", 227: "Win"}.items():
    key(code, name)

# SDL's buttons: A B X Y back guide start, the sticks, the shoulders, the
# D-pad, one more, four paddles, the touchpad.
PADS = {
    "x": ("Xbox Series/XboxSeriesX_", "A B X Y View - Menu Left_Stick_Click Right_Stick_Click LB RB Dpad_Up Dpad_Down Dpad_Left Dpad_Right Share", "LT RT"),
    "n": ("Switch/Switch_", "B A Y X Minus Home Plus Left_Stick_Click Right_Stick_Click LB RB Dpad_Up Dpad_Down Dpad_Left Dpad_Right Square", "LT RT"),
    "3": ("Others/PS3/PS3_", "Cross Circle Square Triangle Select - Start Left_Stick_Click Right_Stick_Click L1 R1 Dpad_Up Dpad_Down Dpad_Left Dpad_Right", "L2 R2"),
    "4": ("Others/PS4/PS4_", "Cross Circle Square Triangle Share - Options Left_Stick_Click Right_Stick_Click L1 R1 Dpad_Up Dpad_Down Dpad_Left Dpad_Right - - - - - Touch_Pad", "L2 R2"),
    "5": ("PS5/PS5_", "Cross Circle Square Triangle Share_Alt - Options_Alt Left_Stick_Click Right_Stick_Click L1 R1 Dpad_Up Dpad_Down Dpad_Left Dpad_Right Microphone - - - - Touch_Pad", "L2 R2"),
}
PS4, PS5 = PADS["4"][0], PADS["5"][0]
for letter, (path, buttons, triggers) in PADS.items():
    for i, name in enumerate(buttons.split()):
        if name == "-":
            continue
        file = f"{path}{name}.png"
        if letter == "5" and name.startswith("Dpad"):  # (all of it is white: which side does not show)
            file = f"{PS4}{name}.png"
        if letter == "4" and name in ("Share", "Options"):  # (with black letters)
            file = f"{PS5}{name}_Alt.png"
        icons.append((f"{letter}b{i}", file))
    for i, name in enumerate(triggers.split()):
        icons.append((f"{letter}t{i}", f"{path}{name}.png"))
    for i, name in enumerate(("Left_Stick", "Right_Stick")):
        icons.append((f"{letter}s{i}", f"{path}{name}.png"))

# ---- the N64's

BIG = 8  # drawn this much larger, then made smaller
DARK, GREY = (28, 28, 28), (92, 92, 96)


def letter(name, scale, up=0):
    """A letter of a key, as a mask."""
    key = Image.open(pack / f"Keyboard & Mouse/Light/{name}_Key_Light.png").convert("RGBA").convert("L")
    face = key.crop((26, 26, 74, 74)).point(lambda v: max(0, min(255, (235 - v) * 255 // 165)))
    size = round(48 * scale)
    mask = Image.new("L", (100, 100))
    mask.paste(face.resize((size, size), Image.Resampling.LANCZOS), (50 - size // 2, 50 - size // 2 - up))
    return mask


def shape(draw_it):
    big = Image.new("RGBA", (100 * BIG, 100 * BIG))
    draw_it(ImageDraw.Draw(big))
    return big.resize((100, 100), Image.Resampling.LANCZOS)


def disc(d, r, color, x=50, y=50):
    d.ellipse([(x - r) * BIG, (y - r) * BIG, (x + r) * BIG, (y + r) * BIG], fill=color)


def darker(color, by=0.72):
    return tuple(round(c * by) for c in color)


def button(color):
    return shape(lambda d: (disc(d, 41, DARK), disc(d, 36, darker(color)), disc(d, 31, color)))


def stamped(picture, mask, color):
    picture.paste(Image.new("RGBA", (100, 100), color + (255,)), (0, 0), mask)
    return picture


def arrow(angle):
    size = 17
    big = Image.new("L", (100 * BIG, 100 * BIG))
    ImageDraw.Draw(big).polygon([(50 * BIG, (50 - size) * BIG), ((50 + size) * BIG, (50 + size * 0.7) * BIG), ((50 - size) * BIG, (50 + size * 0.7) * BIG)], fill=255)
    return big.rotate(angle).resize((100, 100), Image.Resampling.LANCZOS)


def shoulder(points):
    def draw_it(d):
        for grow, color in ((7, DARK), (2, darker(GREY)), (-3, GREY)):
            d.polygon([(x * BIG, y * BIG) for x, y in points], fill=color)
            # Round corners: a thick line along the edge, or a dark one inside it.
            if grow > 0:
                loop = [(x * BIG, y * BIG) for x, y in points + points[:2]]
                d.line(loop, fill=color, width=2 * grow * BIG, joint="curve")
    return shape(draw_it)


def stick():
    def draw_it(d):
        for r, color in ((44, DARK), (39, (70, 70, 74))):
            d.polygon([((50 + r * math.cos(math.pi * (i + 0.5) / 4)) * BIG, (50 + r * math.sin(math.pi * (i + 0.5) / 4)) * BIG) for i in range(8)], fill=color)
        for r, color in ((27, DARK), (24, (196, 196, 200)), (18, (168, 168, 173)), (15, (205, 205, 209)), (8, (168, 168, 173)), (5, (205, 205, 209))):
            disc(d, r, color)
    return shape(draw_it)


WHITE = (245, 245, 245)
LEFT = [(17, 40), (30, 30), (78, 30), (83, 38), (83, 60), (17, 66)]
n64 = {
    "n64_a": stamped(button((52, 92, 214)), letter("A", 1.12), WHITE),
    "n64_b": stamped(button((36, 150, 72)), letter("B", 1.12), WHITE),
    "n64_z": stamped(shoulder([(24, 24), (76, 24), (72, 62), (60, 78), (40, 78), (28, 62)]), letter("Z", 1.0, 1), WHITE),
    "n64_start": button((205, 44, 48)),
    "n64_l": stamped(shoulder(LEFT), letter("L", 0.95, 2), WHITE),
    "n64_r": stamped(shoulder([(100 - x, y) for x, y in LEFT]), letter("R", 0.95, 2), WHITE),
    "n64_stick": stick(),
}
for i, (side, angle) in enumerate((("up", 0), ("down", 180), ("left", 90), ("right", 270))):
    n64[f"n64_c{side}"] = stamped(button((240, 190, 32)), arrow(angle), (70, 50, 8))
    n64[f"n64_d{side}"] = Image.open(pack / f"Switch/Switch_Dpad_{side.capitalize()}.png").convert("RGBA")
icons += n64.items()

rows = (len(icons) + COLUMNS - 1) // COLUMNS
sheet = Image.new("RGBA", (CELL * COLUMNS, CELL * rows))
for i, (name, file) in enumerate(icons):
    # (100 x 100, the last 2 at each side are empty.)
    picture = Image.open(pack / file).convert("RGBA") if isinstance(file, str) else file
    sheet.paste(picture.crop((2, 2, 98, 98)), (i % COLUMNS * CELL, i // COLUMNS * CELL))
sheet.quantize(256, Image.Quantize.FASTOCTREE).save(src / "button_icons.png", optimize=True)
lines = [", ".join(f'"{n}"' for n, _ in icons[i:i + 12]) + "," for i in range(0, len(icons), 12)]
(src / "button_icons.inc").write_text("// Made by tools/make_button_icons.py, as button_icons.png.\n" + "\n".join(lines) + "\n")
print(len(icons), "icons")
