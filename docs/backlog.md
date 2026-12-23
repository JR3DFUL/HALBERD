# Backlog

To test by playing (fixed, checked in scripted runs only)
- 5-5's boss: spitting a player off either side of the arena (a reported freeze, never
  seen in a test; the player used to land where there is no floor).
- Zero-Two: joining during the fight, and winning it with three or four players.
- Boss Battles with two to four players, all the way through, also with Boss Battles Mode Extended.
- Boss Battles Mode Extended's room guarders: beating each of the fifteen (only Big N-Z was beaten in a
  test; the others' rooms were run through and ended by hand).
- Path tracing's steadier light, on a real graphics card.
- Kirby Colors: all three minigames with friends, abilities and Dedede's ride with player 1 in another color.
- Miracle Matter with two or more players: that it now takes twice the hits (or more).
- Real food and Maxim Tomatoes on a ride; combo stars with 3 or 4 players;
  4-5 with 2 or 3 players; Waddle Dee's sled in 5-1 with
  player 2 walking up to it; the leader dying in a pit while another player flies back
  to them; the green balls that shoot Kirby on (3-1, 3-2, 5-1) and the drops in 5-1's
  and 5-2's pits with two or more players; an enemy's hit on King Dedede's ride with two or
  more players; flying
  back to a Kirby in 5-3's elevator; a Kirby walking out of another's way while the
  other walks along.

Known, not started
- Achievements can still be earned with mods on (not with cheats).
- Windows and macOS CI only builds and starts HALBERD; macOS has no screen filters.

Next, in this order
1. Done: Speed is normal in every move the game makes for Kirby.
2. Path tracing: done but for play testing. Its speed on real graphics cards, and the sky's
   smoothness at 144 Hz, can only be judged there.
3. Done: each included mod is all in its own folder.
4. Done: the Japanese game's title, text, HUD and rice ball as options (`japanese.cpp`).
   Its levels and sounds are the same as the USA game's; the staff list is left as it is.
5. Done: asset packs (Esc > Assets) with textures, whole pictures, models, music, sounds and lighting,
   and Dump Assets, which saves them all from the ROM. Models are the game's own format only.

6. Online: done, to test over the real internet, through routers, and between Windows, Linux and macOS.
   Later: joining after the start, ROM hacks and players' own mods.
   HUD: Own (a game on each PC, up to 16 players) has enemies, items, most bosses' health, hits,
   inhaling and piggyback across PCs. Still missing there: what enemies and bosses throw or call,
   bosses' moves, Adeleine's and Miracle Matter's health, flames, shots and held stars of other
   PCs' Kirbys, their forms' own models, the health-share kiss, combining stars, names over the
   others. To test: the boss of 2-5, spitting and food across PCs.

Later
- Custom levels, mod option pages for more types.
- One list of HALBERD's memory areas.

Release notes (`docs/releases`): only what changed since the last release, no feature list.
