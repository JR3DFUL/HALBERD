# Backlog

Reported, not fixed yet
- 5-3: a Kirby brought back to another in the elevator walks ahead into the
  moving shaft and is crushed.
- End-of-level minigame: at the start the Kirbys walk up, then slide apart to
  make room for each other.
- Piggyback: the rider is invisible for a moment as it gets on.
- 5-4 (any room entered by a ladder): player 2 comes in on the wrong side of the
  ladder, then pops into place.
- A Kirby walking out of another's way after spawning or flying back never stops
  while the other walks along.
- King Dedede's ride: not everyone aboard takes damage.
- Gooball cannon: two players inside fire together and overlap; flying back to a
  player inside it never lands.
- The star wipe at a level's start covers only the 4:3 middle in widescreen.

To test by playing (fixed, checked in scripted runs only)
- Real food and Maxim Tomatoes on a ride; combo stars with 3 or 4 players;
  4-5 with 2 or 3 players; Waddle Dee's sled in 5-1.

Later
- Remove `archive/dev-history.bundle` and `patches/decomp-port.patch` from main's
  history (after the branch is tested).
- Custom levels, texture packs, ROM patches (BPS), mod option pages for more types.
- Split `coop.cpp` by section; one list of HALBERD's memory areas.
