# Codes

This page covers the format of cheat files and the GameShark codes they contain.

## File

A cheat file is a `.toml` file in the `cheats` folder of the data folder. HALBERD reads the folder at the start.

```toml
name = "Three Health"
author = "You"
codes = """
# gKirbyHp, 3.0 as a float
810D6E50 4040
810D6E52 0000
"""
```

| Field | Required | Value |
| --- | --- | --- |
| `name` | No | Name in the menu. Without it, the menu shows the file name. |
| `author` | No | Your name |
| `codes` | Yes | One code per line. `#` starts a comment. |
| `code` | No | `true` if the codes change the game's machine code and HALBERD does not detect it |

## Several cheats in one file

```toml
group = "Lives"

[[cheats]]
name = "Ten Lives"
codes = "810D6E4E 000B"

[[cheats]]
name = "Fifty Lives"
codes = "810D6E4E 0033"
```

| Field | Value |
| --- | --- |
| `group` | Name of the group in the menu |
| `[[cheats]]` | One section for each cheat, with `name` and `codes` |

`author` and `code` go above the first `[[cheats]]` and apply to all cheats in the file.

## Code types

A code is an 8-digit and a 4-digit hexadecimal number. `aaaaaa` is the address without its first two digits:
`0x800D6E50` is `0D6E50`.

| Code | Effect |
| --- | --- |
| `80aaaaaa 00vv` | Writes the byte `vv`. |
| `81aaaaaa vvvv` | Writes the two bytes `vvvv`. |
| `D0aaaaaa 00vv` | Runs the next code only if the byte is `vv`. |
| `D1aaaaaa vvvv` | Runs the next code only if the two bytes are `vvvv`. |
| `D2aaaaaa 00vv` | Runs the next code only if the byte is not `vv`. |
| `D3aaaaaa vvvv` | Runs the next code only if the two bytes are not `vvvv`. |
| `5000nnss vvvv` | Runs the next write `nn` times. Each time, adds `ss` to the address and `vvvv` to the value. |

| Rule | Details |
| --- | --- |
| Same effect | `A0` and `F0` are the same as `80`. `A1` and `F1` are the same as `81`. |
| Ignored | `DE`, `EE`, `FF` and `3C` |
| Several conditions | If conditions follow each other, the write runs only if all are true. |
| Addresses | Two-byte codes need an even address. All addresses must be in RDRAM. |
| Timing | HALBERD writes the values once per video frame. |

## Values the user picks

Put `?` in place of digits of the value. The menu then shows a slider for them.

```text
800D6E4F 00??
```

`?` does not work in conditions or in codes that change machine code.

## Codes that change machine code

If the address is in a function of the game, HALBERD changes the code before it recompiles it. The cheat then has a
**Restart** tag. These codes cannot follow a condition.

## Addresses

The addresses of codes for the USA cartridge work. The names and addresses of the game's variables are in
[`kirby.us.data.syms.toml`](../../recomp/symbols/kirby.us.data.syms.toml).

The Nintendo 64 stores the highest byte first. The low half of a 4-byte number at `0x800D6E4C` is at `0x800D6E4E`.

## Error messages

| Message | Cause |
| --- | --- |
| `not a code like 810D6E50 40C0.` | The line does not have 8 and 4 digits. |
| `code type XX is not supported.` | The type is not in the tables above. |
| `this kind of code needs an even address.` | A two-byte code has an odd address. |
| `a repeat (50) must be followed by a write.` | The next code is not a write. |
| `a condition with no code after it.` | The last code is a condition. |
| `the address is past the game's memory.` | The address is not in RDRAM. |
| `a button code: replace the ?s with the buttons first.` | A condition has `?` in its value. |
| `Its address is code in several parts of the game.` | More than one overlay has code at the address. |
