# Actions, their effects and their weapons (2026-12-30)

Executable: `dmc3.exe` of the HD collection, SHA-256 `e454272e…`. What is here are facts in the form of tables: archive slots, numbers,
frames, joints, addresses. No code and no data of the game is in this repository.

## How it was found

Nothing in the archives says which effect an action starts: the class of the character does it in code. So the classes were run as they
are: the real class with its real archive, one game frame after another, on a flat floor, without a window, picture or sound. Enemies
fought by themselves or were put into their states by number; Dante was moved by a made-up pad, with each weapon and four of the styles.
Every start of an effect was noted: the action (script slot, bank, action), its motion frame, the effect's kind and number, and the
matrix it was put on, which is then the matrix of a known joint or keeps still to one.

A row is kept when the start was seen at least twice, at the same frame of the action (or at up to five set frames, or at a steady
interval), at the same place, and in at least 30 of 100 times the action got that far (14 when it was seen six times or more). What the
class starts by chance (two rows) is shown at even steps of the average length.

| | Frames run | Actions seen | Rows |
| --- | --- | --- | --- |
| Enemies and bosses (24 archives) | 5 837 817 | 953 | 661 |
| Dante with ten weapons | 1 991 223 | 234 | 125 |
| Vergil with three weapons | 709 035 | 56 | 42 |

What enemies let fly adds 401 rows of its own (`shot_effects.inc`), below.

Left out, on purpose: seen once (434), only sometimes (203), at no fixed place (87), at any time of the action (68).

Two checks that the run is the game's own: the places of Agni and Rudra on Dante's back came out as the numbers already read from the
record table, to the hundredth; Dante's hand in Cerberus's action 4 / 3 at frame 45 is where the Reader puts it, to a tenth of a unit.

## How an effect takes its place (corrected for 2.0.2)

An effect has a matrix of its own and may be given a parent's: **own × parent**. The own one is what the class puts before the joint's.
Leaving it out had Lady's muzzle flash point up from the hand: the class turns it by 90° and moves it 31.3 along the pistol (0x14008C060).

- parent at `+0xC8`, taken by `+0xD4`: used once at the first update, then let go (0x1402E7F60): the effect stays where it started;
- parent at `+0xC0`, taken by `+0xD8`: read every frame (0x1402E7DE0): the effect goes along.

## What flies

A shot, a rocket, a spent cartridge is an object with code of its own, and carries effects. The way of each was written down frame by
frame, beside the character as it stood at the start, with a target straight ahead (above or below it for the actions of Lady that aim
up or down). The Reader shows the effects on that way; it does not aim, and what the shot does on hitting something is left out.

## Lady (`em034.pac`, class CEm034)

- the flash of the pistols V464 sits on slots 21 and 22, node 0, at frames 4, 25 and 44 of 3/13–15, 20–22, 27–29, 34–36;
- a bullet V463 flies 35 units a tick, a cartridge E745 falls beside it; the rocket launcher's V377 and V543 go with 4/3–5;
- script 13 (Kalina Ann) runs together with script 12 under the same bank and action; played alone it left the launcher in the air.

## Enemies that borrow

The game keeps one table of all effect banks loaded. `em006.pac` and `em007.pac` start effects whose records are in `em000.pac`,
`em000.pac` one of `em007.pac`, `em021.pac` some of `em017.pac`. The Reader takes them when that archive is in the same or the game folder.
The classes of `em006`, `em007` count the slots of `em000.pac`; their motion groups are 0 → slot 9, 3 → slot 10, and 0 → slot 5.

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

## Which motion an action plays

The row of the motion table is the one that opcode 1 names in its **bytes 4 and 5** (0x14005A36F, 0x14005A38A), not the action's own
number: in 58 scripts read, 1598 of 10 983 actions differ, and 1063 that seemed to have no motion have one. Checked against the running
classes: the files they were seen to take (13 enemies, Dante,
Vergil) are the ones the Reader finds in the same row, Dante's 334 rows lane by lane. Five starts of enemies differ: `em031` 0/30 runs on into
the next motion; `em028` 0/18 and `em037` 3/0, 3/1, 3/3 are not explained.

A row holds a file for each player of the figure:

- **A body has two lanes.** The joint's lane is at `+0xF8` (0x140310A90); of a player's 24 joints 2-13 and 23 are lane 1, root and legs
  lane 0. 88 of Dante's actions (aiming) name another file for the legs.
- **Arachne** (`em010`) is two bodies: slot 1 plays packs 7-10, slot 2 packs 11-14.
- **Vergil** (`em035`): slot 25 is told by script 38 and packs 34-37, slot 17 (his other form) by script 43 and packs 39-42, beside the
  body's script 11 and packs 7-10.
- **Yamato in the player's hand**: the blade and the sheath are told apart by opcode 4, bytes 1 and 2 (0x14022E1C3, 0x14022E1EC).

One motion of 1729 (`em026.pac` 11/87) has keys that step back in time; the game plays it, and so does the Reader.

## Where an action begins

Eleven scripts name a start frame (opcode 1, bytes 6–7; `0x7FFF`: the motion's own). For Dante's follow-up blows the class gives it: 92
actions seen, for Vergil's 25: `modules/motion/action_starts.inc`.

## Not known, not shown

- the models of most shots (their effects are shown), what they do on hitting;
- `em023.pac`: its effects keep to no fixed place; V947 and V958 of `em026.pac` are in none of the archives read;
- motions 106–109 of Greed (CEm005) are not in `em000.pac`, so the effects of those actions do not show;
- effects of Lady and Bob as players, of the devil trigger forms and of the style Doppelganger;
- one action running on into the next by itself: a script without the end flag goes on at the motion's end (opcode 0, byte 4, bit 0;
  0x140059B59). The Reader names the motion that follows; each of them is an action of the list;
- actions never reached in the runs;
- the speed and pull of an E (it stays where it starts), its random spread;
- a comparison with the running game by eye.
