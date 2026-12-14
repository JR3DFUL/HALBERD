# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Coverage targets: how to reach each part of the game and what to do there.

Scripts are KIRBY_INPUT_SCRIPT steps (src/input_script.cpp) with decomp
symbols in braces, resolved to addresses by coverage.py. Navigation waits on
game variables rather than counting frames (src/ovl1/game.c game_tick is the
state machine):

  gGameState  1 logos, 3 title, 4-9 attract demos, 10 file select,
              11 planet select, 12 planet map, 15 stage, 16/17 game over,
              18 ending after Miracle Matter, 19 ending after the final boss,
              21 theater cutscene, 22 screen options, 23 theater,
              24 enemy info, 25 sound test, 26 boss-battle menu,
              27/28 minigame menu/setup, 29-31 minigames, 32 minigame results,
              33 boss battles, 34 theater "watch all"
  file select (src/ovl4/ovl4_3.c): D_8015C6D4_ovl4 row 0 Start / 1 Options
              / 2 Delete; D_8015C6E0_ovl4 Options item 0-5 (minigames, enemy
              info, theater, sound test, boss battles, screen); saveCurrentFileNum

Every target starts from a save with file 1 complete (make_save.py), so all
stages, extras and cutscenes are unlocked. Each target dict:
  group, desc   for `coverage.py list`
  env           extra environment (HALBERD_WARP for stages)
  script        the KIRBY_INPUT_SCRIPT; it marks "!target" once the target is
                reached and peeks gGameState while playing
  state         gGameState values that count as "in the target" (the
                harness reports how long the peeks stayed in them)
  save_args     make_save.py arguments (default: file 1 complete)
"""

from collections import OrderedDict

WORLDS = ["Pop Star", "Rock Star", "Aqua Star", "Neo Star", "Shiver Star", "Ripple Star", "Dark Star"]
STAGES = [4, 5, 5, 5, 5, 4, 1]
BOSSES = {1: "Whispy Woods", 2: "Pix", 3: "Acro", 4: "Magman", 5: "HR-H", 6: "Miracle Matter"}

# Title -> file select: tap START until the game state is the file select.
TO_FILE_SELECT = "?{gGameState}==10~START/40@5400"
# File select (cursor on file 1, row Start) -> the planet select.
START_FILE1 = "+60:NONE,?{gGameState}==11~A/30@1800"
HP_FULL = "={gKirbyHp}=0x40C00000"  # 6.0f, a full health bar


def play(seconds, refill_hp=True):
    """Generic play: walk right, jump, inhale/spit, float, step back, in a
    4-second cycle (presses overlap; deltas are VIs after the previous
    step). With refill_hp the health bar is topped up every cycle -- a test
    aid so the scripted player stays in the stage long enough to look at it
    (pits and lives are unaffected)."""
    steps = []
    for _ in range(max(1, int(seconds // 4))):
        steps += ["%{gGameState}"] + ([HP_FULL] if refill_hp else []) + [
            "+0:DRIGHT:100", "+30:A:12", "+80:B:10", "+40:B:6", "+30:A:40", "+60:DLEFT:20"]
    return ",".join(steps)


def idle(seconds, every=4):
    """No input; peek the game state every `every` seconds."""
    return ",".join(["%%{gGameState},+%d:NONE" % (every * 60)] * max(1, int(seconds // every)))


def end(peeks=("gGameState", "D_800BE500", "D_800BE504")):
    return ",".join(["%%{%s}" % p for p in peeks] + ["+30:QUIT"])


def stage_target(w, s, area=None, seconds=60):
    boss = (s == STAGES[w - 1] and w < 7)
    desc = "%s stage %d%s" % (WORLDS[w - 1], s, " (boss: %s)" % BOSSES[w] if boss else "")
    if w == 7:
        desc = "Dark Star" + (" area %d (final boss, 0-2)" % area if area else " (final stage, start)")
    warp = "%d-%d" % (w, s) + ("@%d" % area if area is not None else "")
    return {
        "group": "bosses" if (boss or area) else "stages",
        "desc": desc,
        "env": {"HALBERD_WARP": warp},
        "state": [15],
        "script": ",".join([TO_FILE_SELECT, START_FILE1, "?{gGameState}==15@3600", "!target",
                            "%{D_800BE500}", "%{D_800BE504}", "+120:NONE", "%{D_800BE508}",
                            play(seconds), end()]),
    }


def options_item(item, state):
    """File select -> Options row -> item (0-5) -> confirm; waits for `state`."""
    return ",".join([
        TO_FILE_SELECT,
        "+60:NONE",
        "?{D_8015C6D4_ovl4}==1~DDOWN/30@600",      # row: Options
        "+30:NONE",
        "?{D_8015C6DC_ovl4}==1~A/30@600",          # open the Options list
        "+30:NONE",
        "?{D_8015C6E0_ovl4}==%d~DDOWN/30@900" % item,
        "+30:NONE",
        "?{gGameState}==%d~A/30@900" % state,
    ])


def minigame(index, desc):
    return {
        "group": "minigames",
        "desc": desc + " (1 player)",
        "state": [28, 29, 30, 31, 32],
        # minigame menu (27): D-right picks the game (D_8018EDC4_ovl5), A ->
        # setup (28); A through the setup until a game state (29-31) is up.
        "script": ",".join([
            options_item(0, 27),
            "+60:NONE",
            "?{D_8018EDC4_ovl5}==%d~DRIGHT/40@600" % index,
            "+30:NONE",
            "?{gGameState}==28~A/40@600",
            "+60:NONE",
            "?{gGameState}>=29~A/40@1800",
            "!target",
            # mash A (hop / jump), B, and steer, for about 70 s
            ",".join(["%{gGameState},+0:A:8,+20:A:8,+20:DRIGHT:30,+40:B:8,+20:DLEFT:30,+40:SR:30,+40:SL:30"] * 18),
            end(("gGameState",)),
        ]),
    }


# Theater list (src/ovl5/ovl5_10.c D_80189C98_ovl5): entry -> cutscene id.
THEATER = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 17, 13, 18, 19]


def theater(entry, timeout_s=420):
    return {
        "group": "theater",
        "desc": "Theater entry %d (cutscene %d), watched to the end" % (entry, THEATER[entry]),
        "state": [21],
        "sheet_every": 4.0,
        "script": ",".join([
            options_item(2, 23),
            "+90:NONE",
            "?{D_8018EDD4_ovl5}==%d~DDOWN/20@1200" % entry,
            "+30:NONE",
            "?{gGameState}==21~A/30@600",
            "!target",
            "%{D_800D71E8}",
            "?{gGameState}!=21@%d" % (timeout_s * 60),
            "!done",
            "+120:NONE",
            end(("gGameState",)),
        ]),
    }


TARGETS = OrderedDict()

# --- every stage, bosses included ---------------------------------------------
for _w in range(1, 8):
    for _s in range(1, STAGES[_w - 1] + 1):
        TARGETS["stage-%d-%d" % (_w, _s)] = stage_target(_w, _s)
TARGETS["stage-7-1-final"] = stage_target(7, 1, area=2, seconds=90)

# --- boot, menus, maps ----------------------------------------------------------
TARGETS["attract"] = {
    "group": "menus",
    "desc": "title left alone: attract-mode demo stages and the opening (states 2-9)",
    "state": [2, 3, 4, 5, 6, 7, 8, 9],
    "sheet_every": 4.0,
    "script": ",".join(["?{gGameState}==3@3600", "!title", "?{gGameState}==4@3600", "!target",
                        idle(180), end(("gGameState",))]),
}
TARGETS["worldmap"] = {
    "group": "menus",
    "desc": "planet select and planet maps without the warp: visit every planet, enter maps, walk the cursor",
    "state": [11, 12],
    "script": ",".join([
        TO_FILE_SELECT, START_FILE1, "!target",
        # planet select: step right through all planets, then into one
        ",".join(["+90:DRIGHT:8,%{D_800D6B98}"] * 8),
        "+90:A",
        "?{gGameState}==12@900", "!planetmap",
        "+120:DRIGHT:60", "+90:DUP:30", "+90:DLEFT:90", "+120:DDOWN:30", "+90:DRIGHT:40",
        "+120:B",                                     # back to the planet select
        "?{gGameState}==11@900",
        "+120:DRIGHT:8", "+60:DRIGHT:8", "+90:A",      # Rock Star -> Neo Star
        "?{gGameState}==12@900",
        "+120:DRIGHT:120", "+150:DLEFT:120", "+150:B",
        "?{gGameState}==11@900",                      # (the planet select has no way back)
        idle(8),
        end(("gGameState",)),
    ]),
}
TARGETS["gameover"] = {
    "group": "menus",
    "desc": "1-1 with one life and 1 HP, run into enemies: death, game over screen, continue",
    "env": {"HALBERD_WARP": "1-1"},
    "state": [15, 16, 17, 1, 2, 3],
    "script": ",".join([
        TO_FILE_SELECT, START_FILE1, "?{gGameState}==15@3600",
        "={gKirbyLives}=1", "+60:NONE",
        ",".join(["={gKirbyHp}=0x3F800000,+0:DRIGHT:120,+130:NONE"] * 12),
        "?{gGameState}>=16~DRIGHT/20@1800", "!target",
        idle(40), "+0:A", "+120:A", "+120:START", idle(20),
        end(("gGameState",)),
    ]),
}
TARGETS["erase"] = {
    "group": "menus",
    "desc": "file select Delete on file 1 (the 3-2-1 countdown, not cancelled), then start a new file there",
    "state": [10, 11],
    "script": ",".join([
        TO_FILE_SELECT, "+60:NONE",
        "?{D_8015C6D4_ovl4}==2~DUP/30@600",        # row: Delete
        "+30:NONE",
        "?{D_8015C6DC_ovl4}==2~A/30@600",           # Delete menu
        "+30:NONE",
        "?{D_8015C6E4_ovl4}==1~DDOWN/30@600",       # "yes"
        "+30:A",
        "!target",
        "?{gSaveBuffer1+0x14}==0x99999999@900",     # files[0].level: erased
        "!erased",
        "+240:NONE",
        "?{gGameState}==11~A/40@1200",              # A on the empty file starts a new one
        "!newfile",
        "%{gSaveBuffer1+0x10}", "%{gSaveBuffer1+0x14}",
        idle(16),
        end(("gGameState",)),
    ]),
}
TARGETS["options-screen"] = {
    "group": "menus",
    "desc": "Options > Settings (state 22): sound stereo/mono and display, then back",
    "state": [22],
    "script": ",".join([options_item(5, 22), "!target",
                        "+60:DRIGHT:40", "+60:DDOWN:40", "+60:DLEFT:80", "+100:DUP:80", "+100:DRIGHT:40",
                        "+60:DDOWN:40", idle(8), "+0:A", "?{gGameState}!=22@600", "!left", idle(8),
                        end(("gGameState",))]),
}
TARGETS["enemy-info"] = {
    "group": "menus",
    "desc": "Options > Enemy Info (state 24): page through the cards",
    "state": [24],
    "script": ",".join([options_item(1, 24), "!target", "+120:NONE",
                        # A shows the card under the cursor (or turns the page on an
                        # arrow), R turns the page; B would leave the screen, so only at the end
                        ",".join(["%{gGameState},+0:DRIGHT:8,+40:A,+90:DDOWN:8,+40:A,+90:R:8,+60:A"] * 10),
                        idle(8), "+0:B", "+60:B", idle(8), end(("gGameState",))]),
}
TARGETS["sound-test"] = {
    "group": "menus",
    "desc": "Options > Sound Test (state 25): play music tracks and sound effects",
    "state": [25],
    "script": ",".join([options_item(3, 25), "!target", "+120:NONE",
                        ",".join(["%{gGameState},+0:A,+480:DUP:4"] * 6),
                        "+60:DRIGHT:6",
                        ",".join(["%{gGameState},+60:A,+120:DUP:4"] * 8),
                        idle(8), "+0:B", idle(8), end(("gGameState",))]),
}
TARGETS["boss-battles"] = {
    "group": "menus",
    "desc": "Options > Boss Battles (state 26 menu, then the boss rush, state 33)",
    "state": [33],
    "script": ",".join([options_item(4, 26), "!menu", "+120:NONE",
                        "?{gGameState}==33~A/40@1800", "!target",
                        play(80), end()]),
}
TARGETS["minigame-hop"] = minigame(0, "100-Yard Hop")
TARGETS["minigame-bump"] = minigame(1, "Bumper Crop Bump")
TARGETS["minigame-chase"] = minigame(2, "Checkerboard Chase")

# --- cutscenes ---------------------------------------------------------------
for _e in range(len(THEATER)):
    TARGETS["theater-%02d" % _e] = theater(_e)
TARGETS["theater-all"] = {
    "group": "theater",
    "desc": "Theater 'watch all' (state 34): the first cutscenes back to back (4 minutes)",
    "state": [34],
    "sheet_every": 4.0,
    "script": ",".join([options_item(2, 23), "+90:NONE",
                        "?{D_8018EDD4_ovl5}==17~DUP/20@600", "+30:NONE",
                        "?{gGameState}==34~A/30@600", "!target", idle(240), end(("gGameState",))]),
}
TARGETS["ending-miracle"] = {
    "group": "endings",
    "desc": "ending after Miracle Matter (game state 18, via HALBERD_WARP=state:18)",
    "env": {"HALBERD_WARP": "state:18"},
    "state": [18],
    "sheet_every": 4.0,
    "script": ",".join([TO_FILE_SELECT, START_FILE1.replace("==11", "==18"), "!target",
                        "?{gGameState}!=18@36000", "!done", idle(12), end(("gGameState",))]),
}
TARGETS["ending-final"] = {
    "group": "endings",
    "desc": "ending after the final boss with the credits (game state 19, via HALBERD_WARP=state:19)",
    "env": {"HALBERD_WARP": "state:19"},
    "state": [19],
    "sheet_every": 4.0,
    "script": ",".join([TO_FILE_SELECT, START_FILE1.replace("==11", "==19"), "!target",
                        "?{gGameState}!=19@36000", "!done", idle(12), end(("gGameState",))]),
}



def add_area_targets(area_counts):
    """area-W-S-A for every area after the first of every stage (the first is
    stage-W-S), entered with HALBERD_WARP=W-S@A. area_counts[w][s] is the
    number of areas of stage s of world w (0-based), read by coverage.py from
    the stage table D_800D1F98 in the decomp's ELF."""
    for w, stages in enumerate(area_counts):
        for s, n in enumerate(stages):
            for a in range(1, n):
                name = "area-%d-%d-%d" % (w + 1, s + 1, a)
                if w == 6 and a == 2:
                    continue  # stage-7-1-final
                t = stage_target(w + 1, s + 1, area=a, seconds=20)
                t["group"] = "areas"
                t["desc"] = "%s stage %d, area %d (areas 0-%d)" % (WORLDS[w], s + 1, a, n - 1)
                TARGETS[name] = t
    GROUPS[:] = sorted(set(t["group"] for t in TARGETS.values()))


GROUPS = sorted(set(t["group"] for t in TARGETS.values()))
