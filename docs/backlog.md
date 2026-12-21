# Backlog (reported after v0.2.2)

Cutscenes and widescreen
- 4:3 Cutscenes: only the movie picture stays 4:3; its border/edges extend to the
  sides like the file select. Once that works, make it the fixed behaviour and
  remove the option from the menu.
- 21:9: the sky doesn't reach the top of the screen.
- 2D effects near the edge of the original 4:3 area are cut off in widescreen
  (every wide aspect ratio).

Co-op: spawning, rooms, camera
- Players 2-4 pop in after the level select instead of already being there
  (most visible at 21:9, happens at every aspect ratio).
- Entering a new room: the Kirbys walk in together, then snap onto the track
  from one point once they can be controlled.
- 4-5 / world 4 boss: place each player on one of the four rocks, and turn off
  the walk-ahead at the start there (it walks players into the lava).
- End-of-level minigame: the camera pans down before every player has jumped.
  Seen when P2 jumped first; it did wait when P1 jumped first, or when the others
  joined after the minigame started.

Co-op: piggyback
- Each Kirby in a stack should turn on its own. Now a carrier's turn turns the
  whole stack, and a rider's ability (Spike+Cutter, Rock+Fire) doesn't turn it.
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
- Waddle Dee's sled in 5-1 has some of the boat's problems.
- Health mix-up: P2 took a Maxim Tomato at a level's end while P1 was low. Next
  level both showed 6; P2 inhaled P1 and dropped to 1; P1, spat out, went 6 to 3.
- Gooball cannon: two players inside fire at the same moment and overlap; the
  second should be delayed.
- Gooball cannon: flying back to a player inside it never lands, and rebounds
  until that player is fired out.
