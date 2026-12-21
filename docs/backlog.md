# Backlog (reported after v0.2.2)

Cutscenes and widescreen
- 4:3 Cutscenes: only the movie picture stays 4:3; its border/edges extend to the
  sides like the file select. Once that works, make it the fixed behaviour and
  remove the option from the menu.
- 21:9: the sky doesn't reach the top of the screen.
- 2D effects near the edge of the original 4:3 area are cut off in widescreen
  (every wide aspect ratio).
- Enhancements > Widescreen: rename "Shape" to "Aspect Ratio".

Co-op: spawning, rooms, camera
- Players 2-4 pop in after the level select instead of already being there
  (most visible at 21:9, happens at every aspect ratio).
- Entering a new room: the Kirbys walk in together, then snap onto the track
  from one point once they can be controlled.
- 4-5 / world 4 boss: place each player on one of the four rocks, and turn off
  the walk-ahead at the start there (it walks players into the lava).
- End-of-level minigame: the camera pans down before every player has jumped.

Co-op: piggyback
- Abilities that turn Kirby sideways don't on a rider (Spike+Cutter, Rock+Fire).
- Rock+Fire rider aiming: for a moment after the attack stops, still aiming,
  the player can walk off the carrier.
- P1 riding a carrier that walks up to Waddle Dee's boat: P1 freezes in the air
  and the game softlocks.

Co-op: abilities and items
- P2 had an ability, P1 died, level exited: next level P1 had P2's ability.
  Sometimes it is duplicated on both instead.
- Combo star hits single star: swap the combo (pick which of the pair combines
  with the single at random). Combo star hits combo star: swap their combos.
- Food picked up while riding Dedede doesn't heal every player.
- Waddle Dee boat: if P2/3/4 walks up first, they turn into pink P1, board, then
  turn back; the others fly in as stars.
