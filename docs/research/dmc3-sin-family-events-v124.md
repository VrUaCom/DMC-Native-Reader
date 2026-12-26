# Script Play effects for the sin family's own archives (v124)

Goal: the effects of em006 (Abyss), em007 (Envy) and em008 (Hell Vanguard)
play by themselves while a MotionScript action runs, as they already did for
em000 (CEm000..CEm004, v78 / v123). Read from the HD Collection's `dmc3.exe`
(SHA-256 `e454272e…dd082`; the Steam copy `81c7e619…` has an encrypted
`.text` and was not used). Only addresses, class names, codes, frames and
table entries are recorded.

## Which command class drives which enemy

Every class of the family sends its effects through the same enemy event
handler `0x1401C3130` (dmc3-effect-triggers-recon-v77.md, section 3). What
differs is the AI command class that sends the codes. Each enemy constructor
calls the constructor of its command object:

| Enemy class (constructor) | Command class | Vtable | Its constructor |
| --- | --- | --- | --- |
| CEm000..CEm004 (`0x140093E90` …) | CComEm000 | `0x1404C6A18` | `0x140062A00` |
| CEm005 (`0x1400A9230`) | CComEm005 | `0x1404C7310` | `0x14006CCE0` |
| CEm006 (`0x1400AE800`) | CComEm006 | `0x1404C75E0` | `0x14006E560` |
| CEm007 (`0x1400B0F10`) | CComEm000 | `0x1404C6A18` | `0x140062A00` |
| CEm008 (`0x1400B2F00`) | CComEm008 | `0x1404C7EA0` | `0x1400798F0` |

The vtables come from RTTI (type descriptor, complete object locator), the
pairing from the `call` of each command constructor inside the enemy
constructor. v77 left the CComEm006 pairing open: it is CEm006 only; Envy
uses CComEm000.

## The command tables

Each enemy class has a static descriptor in `.data` whose third and fourth
pointers are its two command tables (byte pairs bank, action; interface
slots `+0x20` and `+0x28` read them through `obj+0x2DF0` / `+0x2DF8`):

| Class | Descriptor | Table 1 | Table 2 |
| --- | --- | --- | --- |
| CEm006 | `0x1405A8B10` | `0x1405A8320` | `0x1405A8218` |
| CEm007 | `0x1405A9920` | `0x1405A8FD0` | `0x1405A8EB8` |
| CEm008 | `0x1405AA580` | `0x1405A9E30` | `0x1405A9D18` |

The first tables are the identity for commands 0..99 (bank 0, action n);
CEm006 continues with bank 3, CEm008 with bank 2 (command 102 = bank 2,
action 2).

## The events

`tools/research/em000_events.py` now runs every command of the four command
classes (vtable length: entries up to the first one outside `.text`) and
writes `modules/motion/em000_events.inc`:

| Command class | Events (command, frame, code) |
| --- | --- |
| CComEm000 | 27, unchanged |
| CComEm005 | 2 |
| CComEm006 | 26 |
| CComEm008 | 27 |

CComEm006 and CComEm008 share most of CComEm000's attack commands (for
example command 0x52: code 3 at frame 76). CComEm008 adds code 0x1F at
frame 230 (command 0x66) and code 0x19 at 203 (command 0x3E8, outside the
tables, so it is not used). Running the script on macOS needed one fix: LLVM
`objdump` prints Intel syntax differently from GNU objdump, which had made
the handler's ×2 scale for code 3 read as 1. The handler rows now match the
committed ones byte for byte.

## In the Reader

- `enemy_effects.cpp` holds one profile per archive: script slot, effect bank
  slot and its classes (em000: 38 / 41; em006: 12 / 15; em007: 8 / 11;
  em008: 21 / 24). The bindings use the archive's own bank slot.
- `effect_profile_registry.cpp` registers em006, em007 and em008 with the
  same Script Play bridge as em000, so their effects start with the script
  action, follow body joints as the handler places them, and end through
  their own records.
- The class event "Death" stays em000's: the death schedules of CEm006,
  CEm007 and CEm008 are not traced (v77 lists their codes, not their timers).

## Measured on the corpus

Read-only probe (Script Play of every action with events, 128 × 128 core
render, effects shown and hidden at the frame with most live effects):

| Archive | Actions tried | With effects | Visible change | Effects |
| --- | --- | --- | --- | --- |
| em008 | 13 | 13 | 3 | E42, G13, G75, P44, V105, V15, V26, V274, V42, V702 |
| em006 | 13 | 4 | 3 | G152, P44 |
| em007 | 14 | 3 | 3 | P44 |
| em000 (before, for comparison) | 14 | 14 | 4 | E42, G13, G152, G75, P44, V105, V15, V26, V274, V42 |

em006's and em007's own banks hold few of the handler's effects (em006: G152,
P44, V703; em007: P44, V412). The game looks effects up by (kind, id) in
every loaded bank, so in a mission another enemy's bank probably supplies the
rest; the Reader plays only what the archive's own bank holds.

## Next

1. CEm005 (Hell Greed, inside em000.pac): its two CComEm005 events.
2. The death schedules of CEm006, CEm007, CEm008.
3. Nevan (CEm028): its 39 states to script actions.
