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
# button>, t<0 left, 1 right trigger> or s<0 left, 1 right stick>.
import pathlib
import sys

from PIL import Image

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

rows = (len(icons) + COLUMNS - 1) // COLUMNS
sheet = Image.new("RGBA", (CELL * COLUMNS, CELL * rows))
for i, (name, file) in enumerate(icons):
    # (100 x 100, the last 2 at each side are empty.)
    sheet.paste(Image.open(pack / file).convert("RGBA").crop((2, 2, 98, 98)), (i % COLUMNS * CELL, i // COLUMNS * CELL))
sheet.quantize(256, Image.Quantize.FASTOCTREE).save(src / "button_icons.png", optimize=True)
lines = [", ".join(f'"{n}"' for n, _ in icons[i:i + 12]) + "," for i in range(0, len(icons), 12)]
(src / "button_icons.inc").write_text("// Made by tools/make_button_icons.py, as button_icons.png.\n" + "\n".join(lines) + "\n")
print(len(icons), "icons")
