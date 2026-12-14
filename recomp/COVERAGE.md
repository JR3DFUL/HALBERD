# halberd-recomp coverage

Which parts of Kirby 64 have been run in `halberd-recomp`, how far, and with
what result. Every row below was produced by the harness in
`recomp/tools/coverage/` on one build and looked at by a person (contact
sheets and per-target stills); nothing here is extrapolated.

Runs recorded here (2026-12-14, Xvfb 1280x1024 + Mesa lavapipe 20.1 on a
4-core machine shared with three other workloads, SDL audio driver `disk`,
default `settings.toml`, i.e. RT64 at 2x internal resolution):

| run | build | targets | result |
|---|---|---|---|
| main | lane/coverage at 73d3a3b (main 4a07579 merged: app, gfx and audio lanes) | the 61 targets of `coverage.py all` | 60 ok, 1 exit-hang after a complete run |
| final | lane/coverage at bceb21f (main 6450576 merged; that merge only adds the Windows/macOS host build and the generate.sh fix, nothing that changes the Linux binary's behaviour) | the areas group (144 targets) plus 8 targets of the main run repeated | 152 ok (152 runs) |

Totals: every one of the 29 stages (30 targets with the final boss), every
one of their 174 areas, the six bosses and the final boss, the three
minigames, all 17 theater entries plus "watch all", both endings with the
credits, enemy info, sound test, settings, boss battles, the planet select
and planet maps, game over, erase, and the attract mode were reached and
run. No crash, no in-game hang. The longest graphics-task stall seen in any
run was 4 s (lavapipe compiling pipelines).

## How the targets are reached

- **Save.** Each run starts from a fresh data directory whose EEPROM image
  `recomp/tools/make_save.py` writes: file 1 complete, i.e. exactly what the
  game's own debug completion `saveForceCompleteFile` leaves (world 8, every
  cutscene watched, 66 shards, all planet flags, enemy cards, 100%),
  generated from the save format in the decomp, not copied from anywhere.
  The game accepts it ("Level 7, 100%" on the file select) and its
  load-time `saveVerify` pass leaves file 1 byte-identical.
- **Navigation.** `KIRBY_INPUT_SCRIPT` steps that wait on game variables
  (decomp symbols resolved from the ELF): tap START until `gGameState` is 10
  (file select), tap A until it is 11, move menu cursors until
  `D_8015C6D4_ovl4`/`D_8015C6E0_ovl4`/... hold the wanted item, and so on.
  No fixed-frame timelines, so CPU load does not break them.
- **Stages** use the test aid `HALBERD_WARP=<world>-<stage>[@<area>]`: the
  first planet select and planet map return at once with that choice (the
  same three variables the menus write when a player confirms), and the
  game loads the stage itself. `@<area>` enters an area the way a door does
  (`D_800BE4FC = 1`, `D_800BE534 = area`, as `func_800F6C40` does).
- **Endings** use `HALBERD_WARP=state:<n>`: the first planet-select dispatch
  in `game_tick` becomes state 18 (ending after Miracle Matter) or 19
  (ending after the final boss, with the credits). Beating the bosses with a
  scripted pad is not realistic; everything from the state on is the game's
  own code.
- **Playing.** In stages the script walks right, jumps, floats, inhales and
  spits in a 4-second cycle and tops the health bar up every cycle (a test
  aid, `=gKirbyHp=6.0`) so the run stays in the stage; pits still kill.
  Menus are driven through their items; minigames are mashed; cutscenes are
  watched to the end without input.
- **Verdicts.** `ok` = exit 0 after the script's QUIT; `crash` = a signal or
  unexpected exit code; `hang` = the graphics-task counter
  (`HALBERD_STATS=60`) flat for 30 s of game time, or no output for 120 s
  (backtraces of all threads are then saved with gdb); `nav-timeout` = a
  wait step gave up (exit 4), i.e. the target was not reached. "s in target"
  is game time from the target mark until the game state left the target's
  states (or the cutscene ended).

## How to reproduce

    # build as in recomp/README.md, then:
    export COVERAGE_OUT=/tmp/halberd-coverage      # results, videos, sheets
    recomp/tools/coverage/coverage.py list         # all targets
    recomp/tools/coverage/coverage.py all          # everything but the areas group
    recomp/tools/coverage/coverage.py run --group areas
    recomp/tools/coverage/coverage.py run stage-6-4 theater-16
    recomp/tools/coverage/coverage.py overview --group stages   # stills, 12 targets per image
    recomp/tools/coverage/coverage.py report       # the table below

It starts Xvfb on `:91` unless one runs there (`COVERAGE_DISPLAY`), uses
Mesa lavapipe, records the window with ffmpeg (2 fps), and needs the ROM at
`../kirby64_decomp/baserom.us.z64` (`KIRBY_ROM`) and the decomp ELF
(`recomp/gen/kirby.us.elf` after `tools/generate.sh`, or the decomp's
`build/kirby.us.elf`) for symbol names. One target takes about 70 s (stages)
to 5 min (endings); `all` about 80 minutes, `--group areas` about 75 minutes
on a 4-core machine. Per target: `run.log`, `video.mp4`, `sheet.png`
(a still every 2-4 s), `result.json`, and `cmd.txt` with the exact command
and script, to rerun one by hand.

SDL's audio driver is `disk` (output to a file that is deleted afterwards).
The runs predate the fix for finding 1, when `dummy` still crashed.

## Results

### Stages and bosses

| target | what | reached | s in target | verdict | longest gfx stall (s) | notes |
|---|---|---|---|---|---|---|
| stage-1-1 | Pop Star stage 1 | yes | 62.0 | ok | 0 | walked to the river with the enemies of the stage start |
| stage-1-2 | Pop Star stage 2 | yes | 62.0 | ok | 0 |  |
| stage-1-3 | Pop Star stage 3 | yes | 62.0 | ok | 0 | castle exterior |
| stage-1-4 | Pop Star stage 4 (boss: Whispy Woods) | yes | 62.0 | ok | 0 | Whispy Woods fight, apples falling |
| stage-2-1 | Rock Star stage 1 | yes | 62.0 | ok | 0 |  |
| stage-2-2 | Rock Star stage 2 | yes | 62.0 | ok | 0 |  |
| stage-2-3 | Rock Star stage 3 | yes | 62.0 | ok | 0 | passed into the next area |
| stage-2-4 | Rock Star stage 4 | yes | 62.0 | ok | 0 | a large dark rock floats overhead; its unlit underside fills the top-right corner black in some frames. It is the same object seen rotating (with its ground shadow) seconds earlier, so judged correct, not a glitch |
| stage-2-5 | Rock Star stage 5 (boss: Pix) | yes | 62.0 | ok | 0 | Pix fight; arena rises into the sky |
| stage-3-1 | Aqua Star stage 1 | yes | 62.0 | ok | 0 |  |
| stage-3-2 | Aqua Star stage 2 | yes | 62.0 | ok | 0 |  |
| stage-3-3 | Aqua Star stage 3 | yes | 62.0 | ok | 0 |  |
| stage-3-4 | Aqua Star stage 4 | yes | 62.0 | ok | 0 | underwater; scripted Kirby makes little progress |
| stage-3-5 | Aqua Star stage 5 (boss: Acro) | yes | 62.0 | ok | 0 | Acro fight |
| stage-4-1 | Neo Star stage 1 | yes | 62.0 | ok | 0 | scripted Kirby stuck near the start |
| stage-4-2 | Neo Star stage 2 | yes | 62.0 | ok | 0 | mine-cart ride |
| stage-4-3 | Neo Star stage 3 | yes | 62.0 | ok | 0 |  |
| stage-4-4 | Neo Star stage 4 | yes | 62.0 | ok | 0 |  |
| stage-4-5 | Neo Star stage 5 (boss: Magman) | yes | 62.0 | ok | 0 | Magman fight |
| stage-5-1 | Shiver Star stage 1 | yes | 62.0 | ok | 0 |  |
| stage-5-2 | Shiver Star stage 2 | yes | 62.0 | ok | 0 | Kirby fell twice (lives 2 to 0) and stayed in the stage |
| stage-5-3 | Shiver Star stage 3 | yes | 62.0 | ok | 0 | went through two doors |
| stage-5-4 | Shiver Star stage 4 | yes | 62.0 | ok | 1.0 | went into the factory interior |
| stage-5-5 | Shiver Star stage 5 (boss: HR-H) | yes | 62.0 | ok | 0 | HR-H fight |
| stage-6-1 | Ripple Star stage 1 | yes | 62.0 | ok | 0 |  |
| stage-6-2 | Ripple Star stage 2 | yes | 62.0 | ok | 0 | went into the next area |
| stage-6-3 | Ripple Star stage 3 | yes | 62.0 | ok | 0 | reached a closed arena room |
| stage-6-4 | Ripple Star stage 4 (boss: Miracle Matter) | yes | 62.0 | ok | 0 | Miracle Matter fight (several forms) |
| stage-7-1 | Dark Star (final stage, start) | yes | 22.0 | ok | 0 | Kirby fell twice: game over after 22 s (the game's behaviour, lives 2). The rest of Dark Star is in area-7-1-1 and stage-7-1-final |
| stage-7-1-final | Dark Star area 2 (final boss, 0-2) | yes | 90.0 | ok | 0 | Zero-Two (0²) fight with Ribbon's crystal gun, 90 s |

### Boot, menus, maps, file select

| target | what | reached | s in target | verdict | longest gfx stall (s) | notes |
|---|---|---|---|---|---|---|
| attract | title left alone: attract-mode demo stages and the opening (states 2-9) | yes | 180.0 | ok | 0 | logos, the opening storybook cutscene (its border draws correctly on this build), title, three demo stages, title, copy-ability tutorial demo |
| worldmap | planet select and planet maps without the warp: visit every planet, enter maps, walk the cursor | yes | 45.2 | exit-hang | 0 | all seven planets on the planet select, Rock Star and Neo Star maps, cursor moved. In this run the process then did not exit after QUIT (exit hang, see Findings); rerun on the final build: ok |
| gameover | 1-1 with one life and 1 HP, run into enemies: death, game over screen, continue | yes | 44.0 | ok | 0 | death at 1 HP, GAME OVER screen for about 55 s, then the logos, title and file select |
| erase | file select Delete on file 1 (the 3-2-1 countdown, not cancelled), then start a new file there | yes | 24.8 | ok | 0 | 3-2-1 countdown, file 1 erased (`gSaveBuffer1` files[0] stage word 0x99999999), A on the empty book started a new file (world 1 stage 1) and the copy-ability prompt |
| options-screen | Options > Settings (state 22): sound stereo/mono and display, then back | yes | 11.3 | ok | 0 | Settings: Stereo/Mono and Display 1-5 changed, back to the file select |
| enemy-info | Options > Enemy Info (state 24): page through the cards | yes | 64.3 | ok | 0 | card pages 1-9 turned, card pictures opened |
| sound-test | Options > Sound Test (state 25): play music tracks and sound effects | yes | 83.0 | ok | 0 | music 1-7 and sound effects 1-7 played (audio produced, not listened to) |
| boss-battles | Options > Boss Battles (state 26 menu, then the boss rush, state 33) | yes | 80.0 | ok | 0 | boss rush started at Whispy Woods (lives 00), 80 s |

### Minigames

| target | what | reached | s in target | verdict | longest gfx stall (s) | notes |
|---|---|---|---|---|---|---|
| minigame-hop | 100-Yard Hop (1 player) | yes | 54.0 | ok | 0 | 1 player and 3 COM, 54 s |
| minigame-bump | Bumper Crop Bump (1 player) | yes | 54.0 | ok | 0 | 1 player and 3 COM, 54 s |
| minigame-chase | Checkerboard Chase (1 player) | yes | 54.0 | ok | 0 | 1 player and 3 COM, 54 s |

### Theater

| target | what | reached | s in target | verdict | longest gfx stall (s) | notes |
|---|---|---|---|---|---|---|
| theater-00 | Theater entry 0 (cutscene 0), watched to the end | yes | 45.5 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-01 | Theater entry 1 (cutscene 1), watched to the end | yes | 40.6 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-02 | Theater entry 2 (cutscene 2), watched to the end | yes | 28.9 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-03 | Theater entry 3 (cutscene 3), watched to the end | yes | 17.6 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-04 | Theater entry 4 (cutscene 4), watched to the end | yes | 32.4 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-05 | Theater entry 5 (cutscene 5), watched to the end | yes | 24.7 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-06 | Theater entry 6 (cutscene 6), watched to the end | yes | 27.7 | ok | 1.0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-07 | Theater entry 7 (cutscene 7), watched to the end | yes | 19.6 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-08 | Theater entry 8 (cutscene 8), watched to the end | yes | 22.2 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-09 | Theater entry 9 (cutscene 9), watched to the end | yes | 51.9 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-10 | Theater entry 10 (cutscene 10), watched to the end | yes | 39.3 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-11 | Theater entry 11 (cutscene 11), watched to the end | yes | 30.5 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-12 | Theater entry 12 (cutscene 12), watched to the end | yes | 33.0 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-13 | Theater entry 13 (cutscene 17), watched to the end | yes | 46.7 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-14 | Theater entry 14 (cutscene 13), watched to the end | yes | 53.1 | ok | 4.0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-15 | Theater entry 15 (cutscene 18), watched to the end | yes | 40.9 | ok | 0 | red-curtain theater frame; back to the Theater menu at the end |
| theater-16 | Theater entry 16 (cutscene 19), watched to the end | yes | 109.8 | ok | 0 | the sketch-style staff credits |
| theater-all | Theater 'watch all' (state 34): the first cutscenes back to back (4 minutes) | yes | 240.0 | ok | 0 | first cutscenes back to back; ran for the 240 s the target allows |

### Endings

| target | what | reached | s in target | verdict | longest gfx stall (s) | notes |
|---|---|---|---|---|---|---|
| ending-miracle | ending after Miracle Matter (game state 18, via HALBERD_WARP=state:18) | yes | 156.7 | ok | 0 | storybook ending, full staff credits, back to the logos |
| ending-final | ending after the final boss with the credits (game state 19, via HALBERD_WARP=state:19) | yes | 151.1 | ok | 1.0 | storybook ending, full staff credits, back to the logos |


### Every area of every stage (final build)

Each area after a stage's first, entered with `HALBERD_WARP=<w>-<s>@<area>` and played for 20 s (`area-<w>-<s>-<area>` targets). A stage's first area is its `stage-` target above; Dark Star's area 2 is `stage-7-1-final`. Every stage's last area is its goal: Kirby lands in the picnic scene, the stage counts as cleared, and the game goes back to the planet map after about 10 s, which is why those areas show "planet map".

| stage | areas entered | verdicts | reached | s in area (min-max) | left the stage early (area: why) | longest gfx stall (s) | notes |
|---|---|---|---|---|---|---|---|
| Pop Star 1 (1-1) | 1, 2, 3, 4 | 4 ok | 4/4 | 10.0-22.0 | 3: planet map; 4: planet map | 0.0 |  |
| Pop Star 2 (1-2) | 1, 2, 3, 4, 5, 6 | 6 ok | 6/6 | 10.0-22.0 | 5: planet map; 6: planet map | 0.0 |  |
| Pop Star 3 (1-3) | 1, 2, 3, 4, 5, 6, 7, 8, 9 | 9 ok | 9/9 | 10.0-22.0 | 9: planet map | 1.0 |  |
| Rock Star 1 (2-1) | 1, 2, 3, 4, 5 | 5 ok | 5/5 | 10.0-22.0 | 3: game over; 5: planet map | 1.0 | area 3 is a quicksand room: Kirby, left standing at its entrance, sinks three times and the game ends (game behaviour) |
| Rock Star 2 (2-2) | 1, 2, 3, 4, 5, 6 | 6 ok | 6/6 | 10.0-22.0 | 6: planet map | 0.0 |  |
| Rock Star 3 (2-3) | 1, 2, 3, 4, 5, 6, 7, 8 | 8 ok | 8/8 | 10.0-22.0 | 8: planet map | 1.0 |  |
| Rock Star 4 (2-4) | 1, 2, 3, 4, 5, 6, 7, 8 | 8 ok | 8/8 | 10.0-22.0 | 8: planet map | 1.0 | the dark floating rock of stage-2-4 again (judged correct) |
| Aqua Star 1 (3-1) | 1, 2, 3, 4, 5, 6 | 6 ok | 6/6 | 10.0-22.0 | 6: planet map | 3.0 |  |
| Aqua Star 2 (3-2) | 1, 2, 3, 4, 5, 6 | 6 ok | 6/6 | 10.0-22.0 | 6: planet map | 1.0 |  |
| Aqua Star 3 (3-3) | 1, 2, 3, 4, 5, 6, 7 | 7 ok | 7/7 | 10.0-22.0 | 7: planet map | 1.0 |  |
| Aqua Star 4 (3-4) | 1, 2, 3, 4, 5, 6 | 6 ok | 6/6 | 10.0-22.0 | 6: planet map | 1.0 |  |
| Neo Star 1 (4-1) | 1, 2, 3, 4, 5, 6 | 6 ok | 6/6 | 10.0-22.0 | 6: planet map | 1.0 |  |
| Neo Star 2 (4-2) | 1, 2, 3, 4, 5, 6, 7 | 7 ok | 7/7 | 10.0-22.0 | 7: planet map | 1.0 |  |
| Neo Star 3 (4-3) | 1, 2, 3, 4, 5 | 5 ok | 5/5 | 10.0-22.0 | 5: planet map | 0.0 |  |
| Neo Star 4 (4-4) | 1, 2, 3, 4, 5, 6, 7 | 7 ok | 7/7 | 10.0-22.0 | 7: planet map | 1.0 |  |
| Shiver Star 1 (5-1) | 1, 2, 3, 4, 5, 6 | 6 ok | 6/6 | 10.0-22.0 | 6: planet map | 0.0 | area 2 shows only Kirby on a flat grey-blue screen, with no ground or scenery. mupen64plus (Glide64mk2, HLE RSP), sent into the same area by a GameShark-style RAM cheat, shows the same picture, so this is how the game draws that area, not a recompilation fault |
| Shiver Star 2 (5-2) | 1, 2, 3, 4, 5, 6 | 6 ok | 6/6 | 10.0-22.0 | 6: planet map | 0.0 |  |
| Shiver Star 3 (5-3) | 1, 2, 3, 4, 5, 6, 7, 8 | 8 ok | 8/8 | 10.0-22.0 | 8: planet map | 0.0 |  |
| Shiver Star 4 (5-4) | 1, 2, 3, 4, 5, 6, 7 | 7 ok | 7/7 | 10.0-22.0 | 7: planet map | 0.0 |  |
| Ripple Star 1 (6-1) | 1, 2, 3 | 3 ok | 3/3 | 10.0-22.0 | 3: planet map | 0.0 |  |
| Ripple Star 2 (6-2) | 1, 2, 3, 4, 5, 6 | 6 ok | 6/6 | 10.0-22.0 | 5: planet map; 6: planet map | 0.0 |  |
| Ripple Star 3 (6-3) | 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 | 11 ok | 11/11 | 10.0-22.0 | 11: planet map | 1.0 | area 10: a dark night sky shows above the walls when the camera tilts |
| Dark Star 1 (7-1) | 1 | 1 ok | 1/1 | 22.0-22.0 | - | 0.0 | area 1 only; area 2 is stage-7-1-final |

### Main-run targets repeated on the final build

| target | reached | s in target | verdict | longest gfx stall (s) |
|---|---|---|---|---|
| stage-1-1 | yes | 62.0 | ok | 0 |
| stage-7-1-final | yes | 90.0 | ok | 0 |
| attract | yes | 180.0 | ok | 0 |
| worldmap | yes | 45.3 | ok | 0 |
| theater-16 | yes | 109.8 | ok | 0 |
| ending-final | yes | 151.0 | ok | 0 |
| minigame-chase | yes | 54.0 | ok | 2.0 |
| sound-test | yes | 83.0 | ok | 1.0 |

## Findings

1. **Fixed since: `SDL_AUDIODRIVER=dummy` corrupted the heap (`src/audio.cpp`).**
   The device is now opened without `SDL_AUDIO_ALLOW_SAMPLES_CHANGE`, so
   SDL sizes its buffer for the period it actually uses; the CI renderer
   test runs with `dummy` again. As found:
   On the merged build every start with the dummy driver aborted before the
   game ran (`Fatal glibc error: malloc.c:4376 ... assertion failed`, in
   `check_stored_rom`; 3 of 3 runs). valgrind: SDL 2.30's audio thread
   (`SDLAudioP2`) memsets 4096 bytes into a 3840-byte block allocated by
   `SDL_OpenAudioDevice` from `halberd::audio_init`, i.e. a 512-frame period
   into a 480-frame buffer (`want.samples = 480` with
   `SDL_AUDIO_ALLOW_SAMPLES_CHANGE`; the dummy driver reports 512 frames).
   The audio lane's own build has the same invalid writes under valgrind;
   it just does not crash there. With the `disk` driver the period stays at
   480 frames and valgrind shows no invalid write, so the harness uses
   `disk`. Users with a real device are probably unaffected (not checked on
   real hardware). The headless instructions (README "Headless (CI)") use `dummy`, so
   anyone running them hits this. Fix in `audio.cpp` (e.g. ask for a
   power-of-two period, or no `SDL_AUDIO_ALLOW_SAMPLES_CHANGE`).
2. **Bounded since: the process could hang on exit (RT64 shutdown race).**
   `arm_teardown_guard()` in `src/main.cpp` now ends the process with the
   requested exit code if teardown is still running 10 s after the quit,
   printing `[halberd] runtime teardown timed out`; the harness still
   reports such a run as `exit-hang`. As found: 1 of the 61 main-run targets (worldmap) ran its whole
   script, requested the quit, and never exited. gdb: the main thread waits in
   `ultramodern::join_event_threads`, the gfx thread in
   `RT64::Application::end` → `~RasterShaderCache` → `~CompilationThread`
   joining an "RT64 Shader" thread blocked in `descQueueChanged.wait`.
   `CompilationThread::~CompilationThread` clears `threadRunning` without
   holding `descQueueMutex` before `notify_all`, so a thread that has just
   evaluated the wait predicate misses the wakeup and waits forever. RT64 is
   used unmodified, so the host has to bound the teardown: for example arm
   `alarm()` in `arm_teardown_guard()` so `exit_after_teardown_failure` runs
   after a few seconds. In the final-build run the same target exited cleanly;
   none of the 152 final-build runs hung on exit. The harness reports this case as `exit-hang`.
3. Not defects, but easy to mistake for one:
   - The planet select has no way back to the file select
     (`src/ovl4/ovl4_4.c` handles only the D-pad and A/START).
   - Each time the file select loads the save, `saveVerify` also runs on
     erased files whose checksum is valid and rewrites a few of their bytes
     (percentage, clamped records, planet flags). The file still reads as
     empty because its stage word stays 0x99999999. This is the game's own
     code (`func_800B87E0`), not the recompilation.
   - Several area targets end early, which is game behaviour: entering a
     stage's last area plays the stage-clear dance and returns to the planet
     map; Rock Star 1 area 3 is quicksand, and Kirby left standing there sinks
     three times, so the game ends.
   - Kirby 64 has no file copy. The file select offers Start, Options and
     Delete (`src/ovl4/ovl4_3.c`).
4. The storybook cutscene border, a known gfx issue before the merge,
   draws correctly on the merged build: the opening, the endings and the
   attract mode show the checkered frame.

## Not covered

- Clearing stages, collecting shards, ability combos, the true progression
  from a new file: scripted play does not get far into a stage, so most of
  each area beyond its entrance is unvisited. The areas group enters every
  area of every stage at its entrance instead.
- The final-boss fight is run for 90 s, not won; the endings are entered via
  the state test aid rather than by winning.
- Two- to four-player minigames (the menu was offered one player).
- Pictures are checked against expectation, not against hardware or a
  reference emulator (except where noted). Audio was produced but not
  listened to. Only Mesa lavapipe was used, no hardware GPU.
- Kirby 64 has no file copy: the file select offers Start, Options and
  Delete only (`src/ovl4/ovl4_3.c`); Delete is covered.
