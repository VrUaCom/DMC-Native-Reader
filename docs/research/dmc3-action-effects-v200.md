# Actions, their effects and their weapons (2026-12-30)

Executable: `dmc3.exe` of the HD collection, SHA-256 `e454272e…`. What is here are facts in the form of tables: archive slots, numbers,
frames, joints, addresses. No code and no data of the game is in this repository.

## How it was found

Nothing in the archives says which effect an action starts: the class of the character does it in code. So the classes were run as they
are: the real class with its real archive, one game frame after another, on a flat floor, without a window, picture or sound. Enemies
fought by themselves or were put into their states by number; Dante was moved by a made-up pad, with each weapon and four of the styles.
Every start of an effect was noted: the action (script slot, bank, action), its motion frame, the effect's kind and number, and the
matrix it was put on, which is then the matrix of a known joint or keeps still to one.

A row is kept when the start was seen at least twice, at the same frame of the action (or at a steady interval), at the same place, and
in at least 30 of 100 times the action got that far.

| | Frames run | Actions seen | Rows |
| --- | --- | --- | --- |
| Enemies and bosses (24 archives) | 3 176 743 | 574 | 258 |
| Dante with ten weapons | 1 564 989 | 234 | 116 |

Left out, on purpose: seen once (276), at any time of the action (142), only sometimes (130), at no fixed place (92), started by flying
shots and spent cartridges, which move by code of their own.

Two checks that the run is the game's own: the places of Agni and Rudra on Dante's back came out as the numbers already read from the
record table, to the hundredth; Dante's hand in Cerberus's action 4 / 3 at frame 45 is where the Reader puts it, to a tenth of a unit.

## Where the effects are

An enemy's effects are in its own bank or in `static_effect.pac`. **Dante's are in the bank of the weapon** (`plwp_*.pac`) or in
`static_effect.pac`; `pl000.pac` has none. So a weapon has to be on him for its effects to show.

## Model effects (E, mode 5)

- `+0x211` set: the model is the HD one at `+0x212`, else the one at `+0x28` (0x1402E4598). All 537 records of the banks read resolve to a
  model with a texture that way.
- An older model has the text `1` in place of a texture; the game never draws it (0x1402E461A).
- `+0x56` set: the texture slides, from `+0x1DC` / `+0x1E0`, by `+0x1E4` / `+0x1E8` a tick (0x1402E4A0E).

## Growth and turning (every E)

Per axis up to three keys, each reached evenly in its ticks, then held, or repeated when the loop byte is set.

| | on | loop | ticks (i16, key × axis) | start | keys (f32, key × axis) |
| --- | --- | --- | --- | --- | --- |
| scale (0x1402E56C0) | `+0x88` | `+0x8B` | `+0x8E` | `+0xA8` | `+0xB4` |
| turn in degrees (0x1402E53F0), when `+0xE4` is 1 | `+0xE8` | `+0xEB` | `+0xEE` | `+0x108` | `+0x114` |

`+0xE4` = 0: a steady turn of `+0x144` degrees a tick (0x1402E5050). The random spread of these (`+0x204`) is left out.

## Weapons on Dante

`weapon+0x128` points at up to 64 place records (0x60 bytes); the script's opcode 3 gives the state. Byte 0 of a record is the branch:
0 hangs the model from the joint at the offset; a higher number lets it **move by a motion file of its own archive**, its root at that joint,
from the moment the state is called.

| Weapon | Motion pack (archive slot) | File |
| --- | --- | --- |
| Cerberus | 4 | the branch; file 0 while it hangs at the hip |
| Agni and Rudra | 4 | the branch |
| Nevan | 3 | the branch |
| Artemis | 3 | the branch |
| Kalina Ann | 5 | the branch |
| Rebellion | 4 | the branch less one |
| Shotgun | 3 | the branch less one |

The pistols are two models with two places each. Shotgun, Spiral and Kalina Ann have no place on the back: the game draws them in the hand
only, and the Reader shows them there. The chain between the rods of Cerberus hangs by physics that is not known: it is not shown on him.

## Parts of enemies that move by files of their own

Dullahan's core (`em012` slot 3), Geryon's carriage and flames (`em029` 13, 17, 21, 25, 29), Beowulf's tail and wings (`em030` 3, 5),
Arkham's second body (`em032` 2), Vergil's second blade (`em035` 25). See `modules/motion/own_motions.cpp`.

`CEm025` (Cerberus) counts four more slots after the eighth than the file has; with that shift every slot it asks for is of the kind it
expects, and it runs. The table uses the file's own slots.

## Where an action begins

Eleven scripts name a start frame (opcode 1, bytes 6–7; `0x7FFF`: the motion's own). For Dante's follow-up blows the class gives it: 92
actions seen, `modules/motion/action_starts.inc`.

## Not known, not shown

- shots in flight, what they leave behind, and hits;
- effects of Vergil, Lady and Bob as players, of Dante's devil trigger forms and of the style Doppelganger;
- actions never reached in the runs; Jester, the Fallen, the chess pieces and Abyss were reached the least;
- the speed and pull of an E (it stays where it starts), its random spread;
- a comparison with the running game by eye.
