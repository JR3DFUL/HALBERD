# Online

This page covers playing co-op over the internet.

Online is **Partial**. It is highly experimental and has had little testing outside one computer. Players can lose the
connection or see different things.

## Requirements

- Every player has the same version of HALBERD.
- Every player has their own ROM.
- ROM hacks are off.
- Only the [mods that come with HALBERD](enhancements.md#included-mods) are on.

## Host a room

1. Open **Online** in the menu.
2. Enter a name in **Name**.
3. Set **Players on This PC** to the number of players at your computer, 1 to 4.
4. Select **Host a Room**.
5. Select **Copy** next to **Room Code** and send the code to the other players.
6. Set the options in **Settings**.
7. Wait until the players are in the list.
8. Select **Start**. HALBERD restarts for everyone.

The room code contains the internet address of the host. Give it only to people you know.

## Join a room

1. Open **Online** in the menu.
2. Enter a name in **Name**.
3. Set **Players on This PC** to the number of players at your computer.
4. Paste the code into **Room Code**.
5. Select **Join**.
6. Wait until the host selects **Start**.

With the HUD set to Own, you can also join while the others play. With Shared, you join when the host selects
**Start Again**.

## If a player cannot connect

1. The player who joins sends the **Guest Code** on their screen to the host.
2. The host enters it in **Guest Code** and selects **Let In**.

If the player still cannot connect:

1. Allow HALBERD in the firewall of the host's computer.
2. Forward UDP port 26464 to the host's computer in the router.

## Settings

The host changes these settings. HUD cannot change after the start.

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| HUD | Own (Up to 16 Players), Shared (Up to 4 Players) | Own | Own: each computer has its own camera and HUD, with up to 4 players on it. Shared: all players have one camera and one HUD, as in co-op on one computer. |
| Player Bounds | Room, Stage, Planet, Free Roam | Room | Sets how far players can be from each other. Works only with Own. |
| Friendly Fire | On, Off | Off | See the [co-op options](co-op.md#options). |
| Swallowing Kirby Damage | Nothing, 1 Health, Instakill | 1 Health | See the [co-op options](co-op.md#options). |
| Swallowing Kirby Steals | Nothing, Health, Ability, Health + Ability | Health + Ability | See the [co-op options](co-op.md#options). |

| Player Bounds | Effect |
| --- | --- |
| Room | Players can go anywhere in the room. If one player enters the next room, all players go there. |
| Stage | Players can go anywhere in the stage. If one player finishes it, it ends for all. |
| Planet | Players can go to any stage on the planet the host is on. |
| Free Roam | Players can go anywhere. |

## During the game

- HALBERD uses the save, mods, options and cheats of the host. Each player keeps their own
  [Kirby color](enhancements.md#kirby-colors).
- HALBERD saves progress only on the host's computer. The saves of the other players do not change.
- The host can change Player Bounds, mods, mod options and cheats. The changes apply to everyone. Those with a
  **Start Again** tag apply when the host selects **Start Again**.
- With Own, players in the same room share enemies, items, bosses, breakable blocks and moving platforms. The positions can
  differ for a moment between computers.
- With Own, each player starts the Boss Battles on their own computer. All players then fight the same boss.
- The minigames for four players work only with Shared.

| Action | Input |
| --- | --- |
| Add a player on your computer | Press Start on another controller, if there is a free place. |
| Remove a player on your computer | Disconnect the controller. |
| Leave the room | Select **Leave** in **Online**. |
| End the room | The host selects **Close Room**. |
