# Coverage

This page lists which parts of the game run in HALBERD v0.3.3 and what is not tested.

## Test run

| Field | Value |
| --- | --- |
| Date | December 24, 2026 |
| Version | v0.3.3, the released Linux x64 download |
| Settings | Default |
| Players | 1 |
| Graphics | Mesa lavapipe, which draws on the processor. No graphics card is used. |
| Parts tested | 205 |
| Passed | 205 |
| Crashes, freezes | None |
| Longest pause in the picture | 6 seconds, in theater entry 14 |

A part passes if the script reaches it, plays it for its full time, and HALBERD then closes normally. The pictures of all
205 parts were also checked for visible faults. None were found.

## Stages and bosses

Each stage is played from its start.

| Stage | Seconds played | Longest pause (s) | Notes |
| --- | --- | --- | --- |
| Pop Star 1 (1-1) | 62 | 2 |  |
| Pop Star 2 (1-2) | 62 | 3 |  |
| Pop Star 3 (1-3) | 62 | 3 |  |
| Pop Star 4 (1-4) | 62 | 0 | Boss: Whispy Woods |
| Rock Star 1 (2-1) | 62 | 1 |  |
| Rock Star 2 (2-2) | 62 | 1 |  |
| Rock Star 3 (2-3) | 62 | 1 |  |
| Rock Star 4 (2-4) | 62 | 1 |  |
| Rock Star 5 (2-5) | 62 | 1 | Boss: Pix |
| Aqua Star 1 (3-1) | 62 | 1 |  |
| Aqua Star 2 (3-2) | 62 | 1 |  |
| Aqua Star 3 (3-3) | 62 | 2 |  |
| Aqua Star 4 (3-4) | 62 | 1 |  |
| Aqua Star 5 (3-5) | 62 | 1 | Boss: Acro |
| Neo Star 1 (4-1) | 62 | 1 |  |
| Neo Star 2 (4-2) | 62 | 0 |  |
| Neo Star 3 (4-3) | 62 | 1 |  |
| Neo Star 4 (4-4) | 62 | 1 |  |
| Neo Star 5 (4-5) | 62 | 0 | Boss: Magman |
| Shiver Star 1 (5-1) | 62 | 0 |  |
| Shiver Star 2 (5-2) | 62 | 1 |  |
| Shiver Star 3 (5-3) | 62 | 1 |  |
| Shiver Star 4 (5-4) | 62 | 1 |  |
| Shiver Star 5 (5-5) | 62 | 1 | Boss: HR-H |
| Ripple Star 1 (6-1) | 62 | 1 |  |
| Ripple Star 2 (6-2) | 62 | 1 |  |
| Ripple Star 3 (6-3) | 62 | 1 |  |
| Ripple Star 4 (6-4) | 62 | 1 | Boss: Miracle Matter |
| Dark Star 1 (7-1) | 30 | 1 | Kirby falls until the game is over. The script does not fly over the gaps. |
| Dark Star, final room | 90 | 1 | Boss: Zero-Two |

## Rooms

Every other room of each stage is entered at its door and played for 22 seconds. The last room of a stage is its goal: the
stage counts as cleared, and the game returns to the level select after 10 seconds.

| Stage | Rooms entered | Passed | Longest pause (s) | Notes |
| --- | --- | --- | --- | --- |
| Pop Star 1 (1-1) | 2 to 5 | 4 of 4 | 1 | Room 4 leads into the goal. |
| Pop Star 2 (1-2) | 2 to 7 | 6 of 6 | 2 | Room 6 leads into the goal. |
| Pop Star 3 (1-3) | 2 to 10 | 9 of 9 | 2 |  |
| Rock Star 1 (2-1) | 2 to 6 | 5 of 5 | 2 | Room 4 has quicksand. The script stays in it until the game is over. |
| Rock Star 2 (2-2) | 2 to 7 | 6 of 6 | 1 |  |
| Rock Star 3 (2-3) | 2 to 9 | 8 of 8 | 1 |  |
| Rock Star 4 (2-4) | 2 to 9 | 8 of 8 | 1 |  |
| Aqua Star 1 (3-1) | 2 to 7 | 6 of 6 | 5 |  |
| Aqua Star 2 (3-2) | 2 to 7 | 6 of 6 | 1 |  |
| Aqua Star 3 (3-3) | 2 to 8 | 7 of 7 | 1 |  |
| Aqua Star 4 (3-4) | 2 to 7 | 6 of 6 | 1 |  |
| Neo Star 1 (4-1) | 2 to 7 | 6 of 6 | 2 |  |
| Neo Star 2 (4-2) | 2 to 8 | 7 of 7 | 1 |  |
| Neo Star 3 (4-3) | 2 to 6 | 5 of 5 | 1 |  |
| Neo Star 4 (4-4) | 2 to 8 | 7 of 7 | 1 |  |
| Shiver Star 1 (5-1) | 2 to 7 | 6 of 6 | 1 | Room 3 shows only Kirby on a gray background. The original game does the same in an emulator. |
| Shiver Star 2 (5-2) | 2 to 7 | 6 of 6 | 1 |  |
| Shiver Star 3 (5-3) | 2 to 9 | 8 of 8 | 1 |  |
| Shiver Star 4 (5-4) | 2 to 8 | 7 of 7 | 1 |  |
| Ripple Star 1 (6-1) | 2 to 4 | 3 of 3 | 1 |  |
| Ripple Star 2 (6-2) | 2 to 7 | 6 of 6 | 1 | Room 6 leads into the goal. |
| Ripple Star 3 (6-3) | 2 to 12 | 11 of 11 | 1 |  |
| Dark Star 1 (7-1) | 2 to 2 | 1 of 1 | 1 | The third room is the final boss, listed above. |

Rooms are counted from 1, as in `HALBERD_WARP=1-1@1` for the second room of stage 1-1.

## Menus and other modes

| Part | What the script does | Seconds | Longest pause (s) |
| --- | --- | --- | --- |
| Title screen without input | Waits through the demos and the opening | 180 | 1 |
| Planet select and level select | Visits every planet and opens two level selects | 45.3 | 1 |
| Game over | Loses the last life, then returns to the file select | 44 | 1 |
| Delete a file | Deletes file 1 and starts a new game in it | 24.8 | 1 |
| Settings | Changes sound and display | 11.3 | 1 |
| Enemy Info | Turns the pages and opens cards | 64.3 | 1 |
| Sound Check | Plays songs 1 to 7 and sound effects 1 to 7 | 83 | 1 |
| Boss Battles | Fights Whispy Woods | 80 | 1 |
| 100-Yard Hop | Plays against three computer players | 54 | 1 |
| Bumper Crop Bump | Plays against three computer players | 54 | 1 |
| Checkerboard Chase | Plays against three computer players | 54 | 1 |

## Cutscenes and endings

| Part | Seconds | Longest pause (s) |
| --- | --- | --- |
| Theater entry 0 | 45.9 | 1 |
| Theater entry 1 | 40.9 | 1 |
| Theater entry 2 | 28.9 | 1 |
| Theater entry 3 | 17.8 | 1 |
| Theater entry 4 | 32.5 | 1 |
| Theater entry 5 | 24.9 | 1 |
| Theater entry 6 | 27.8 | 2 |
| Theater entry 7 | 19.8 | 1 |
| Theater entry 8 | 22.3 | 1 |
| Theater entry 9 | 52.2 | 1 |
| Theater entry 10 | 39.6 | 1 |
| Theater entry 11 | 30.7 | 1 |
| Theater entry 12 | 33.2 | 1 |
| Theater entry 13 | 47.1 | 1 |
| Theater entry 14 | 53.3 | 6 |
| Theater entry 15 | 41.1 | 1 |
| Theater entry 16 | 110.8 | 1 |
| Theater, all entries in a row (first 4 minutes) | 240 | 1 |
| Ending after Miracle Matter, with credits | 158 | 1 |
| Ending after Zero-Two, with credits | 151.7 | 1 |

## Not tested in this run

- Playing a stage from its start to its goal. The script does not get far, so most of each room is not visited.
- Collecting crystal shards and combining abilities
- Winning against a boss. The endings are started directly.
- Co-op, online play, and minigames with more than one player
- Mods, cheats, asset packs, ROM hacks and the Japanese version
- Effects, path tracing, filters, widescreen and higher frame rates
- Windows, macOS and real graphics cards
- How the sound is heard. The script only checks that sound is made.

[Status](../docs/status.md) lists the known issues.

## Method

The game starts with a save made by `recomp/tools/make_save.py`, in which file 1 is complete. A script presses the buttons
and reads the game's variables to know where it is. Stages and rooms are entered with `HALBERD_WARP`. In stages, the
script walks, jumps, floats and inhales, and fills Kirby's health every 4 seconds.

| Result | Meaning |
| --- | --- |
| `ok` | HALBERD closes normally after the script. |
| `crash` | HALBERD ends unexpectedly. |
| `hang` | The picture stops for 30 seconds, or there is no output for 120 seconds. |
| `exit-hang` | HALBERD does not close after the script. |
| `nav-timeout` | The script does not reach the part. |

## Run it

Requirements: Linux, Python 3, Xvfb, ffmpeg, gdb and Mesa's lavapipe.

1. [Build HALBERD](README.md#building).
2. Set the path of your ROM and the folder for the results:

   ```sh
   export KIRBY_ROM=/path/to/your/kirby64.z64
   export COVERAGE_OUT=/tmp/halberd-coverage
   ```

3. Run the parts:

   ```sh
   recomp/tools/coverage/coverage.py list                 # names of all parts
   recomp/tools/coverage/coverage.py run stage-6-4        # some parts
   recomp/tools/coverage/coverage.py all                  # all parts except the rooms
   recomp/tools/coverage/coverage.py run --group areas    # the rooms
   ```

One part takes 40 seconds to 5 minutes. All 205 take about 2.5 hours, or 50 minutes if you run three at a time with a
different `COVERAGE_DISPLAY` for each.

| Variable | Default | Value |
| --- | --- | --- |
| `KIRBY_ROM` | `baserom.us.z64` in the main folder | Path of the ROM |
| `HALBERD_BIN` | `recomp/build/halberd-recomp` | Program to test |
| `COVERAGE_OUT` | `/tmp/halberd-coverage` | Folder for logs, videos and pictures |
| `COVERAGE_DISPLAY` | `:91` | Display for Xvfb |

The results contain pictures of the game. Do not add them to the repository.
