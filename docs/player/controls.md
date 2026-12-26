# Controls

This page covers the default bindings, how to change them, and controller support.

## Default bindings

Player 1 uses the keyboard. Players 2 to 4 use controllers. The keys and buttons below are the same for every player.

| Nintendo 64 button | Action in a level | Keyboard | Controller |
| --- | --- | --- | --- |
| A | Jump, fly | X | A |
| B | Inhale, attack | C | X |
| Z | Hold to run. Hold to walk with [Always Run](enhancements.md#kirby-tweaks) on. | Z | Left or right trigger |
| Start | Start, pause | Enter | Start |
| L | Take out ability | A | Left shoulder |
| R | Take out ability | S | Right shoulder |
| D-pad up | Enter a door, climb | Up arrow, W | D-pad up, left stick up |
| D-pad down | Duck, swallow | Down arrow, S | D-pad down, left stick down |
| D-pad left | Walk left | Left arrow, A | D-pad left, left stick left |
| D-pad right | Walk right | Right arrow, D | D-pad right, left stick right |
| C up | Take out ability | I | Y, right stick up |
| C down | Take out ability | K | Right stick down |
| C left | Take out ability | J | Right stick left |
| C right | Take out ability | L | B, right stick right |
| Control stick | | W, A, S, D | Left stick |

The controller names are those of an Xbox controller. The menu shows the names of your controller.

| Function | Keyboard | Controller |
| --- | --- | --- |
| Open the menu | Esc | Back |
| Fullscreen on or off | F11, Alt+Enter | |
| Quit | Ctrl+Q | |

## Choose a keyboard or controller

1. Open the menu and select **Controls**.
2. Select the page of the player.
3. Turn **Keyboard** and **Controller** on or off.

You can turn on one, both or neither. If two players use the same keys, the page names the other player.

## Change a button

1. Open the player's page in **Controls**.
2. Select the binding next to the button.
3. Press the new key or controller button.

| Task | Input |
| --- | --- |
| Add another binding to a button | Select **+** |
| Clear a binding | Right-click it, or select it and press Backspace |
| Cancel | Esc |
| Restore the player's default bindings | Select **Reset to Defaults** |

You can change the menu key in the same way. The fullscreen and quit keys are in
[`settings.toml`](settings.md#settings-file).

## Controller settings

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| Gamepad | Auto, or a connected controller | Auto | Sets which controller the player uses. Auto gives out controllers in the order they are connected. |
| N64 Stick | Left Stick, Right Stick, None | Left Stick | Sets which stick is the control stick. |
| Rumble | 0% to 100% | 100% | Sets the strength of the vibration. |
| Stick Deadzone | 0.00 to 0.50 | 0.12 | Ignores stick movement below this value. |

## Controllers that are not recognized

1. Get the mapping of your controller in SDL's `gamecontrollerdb.txt` format.
2. Save it as `gamecontrollerdb.txt` in the [data folder](saves.md#data-folder).
3. Restart HALBERD.
