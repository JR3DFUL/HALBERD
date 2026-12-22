# Backlog

To test by playing (fixed, checked in scripted runs only)
- 5-5's boss: spitting a player off either side of the arena (a reported freeze, never
  seen in a test; the player used to land where there is no floor).
- Zero-Two: joining during the fight, and winning it with three or four players.
- Boss Battles with two to four players, all the way through, also with Boss Battles Extended.
- Kirby Colors: all three minigames with friends, abilities and Dedede's ride with player 1 in another color.
- Miracle Matter with two or more players: that it now takes twice the hits (or more).
- Real food and Maxim Tomatoes on a ride; combo stars with 3 or 4 players;
  4-5 with 2 or 3 players; Waddle Dee's sled in 5-1 with
  player 2 walking up to it; the leader dying in a pit while another player flies back
  to them; the gooball cannon (5-1, 5-2)
  with two or more players inside; an enemy's hit on King Dedede's ride with two or
  more players; flying
  back to a Kirby in 5-3's elevator; a Kirby walking out of another's way while the
  other walks along.

Known, not started
- Achievements can still be earned with cheats or mods on.
- The goal minigame waits 10 seconds for a player who has not jumped, then ends.
- Windows and macOS CI only builds and starts HALBERD; macOS has no screen filters.
- Settings read by the drawing code while the menu changes them have no lock (filters).

Next, in this order
1. Done: Speed is normal in every move the game makes for Kirby.
2. Path tracing.
3. The included mods as real mod files, made with the tools Kirby 64 modders use. Kirby Colors is one;
   next Kirby Tweaks.
4. The Japanese version of the game (needs a dump of it to build and test with).
5. Asset packs: a page for texture packs (RT64's format) with a switch and order for each,
   and dumping textures while playing. Models after that.

Later
- Custom levels, mod option pages for more types.
- Split `coop.cpp` by section; one list of HALBERD's memory areas.

Release notes (`docs/releases`): only what changed since the last release, no feature list.
