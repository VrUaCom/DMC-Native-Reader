# 2.0.0 candidate: what is accepted

Date: 2026-12-30. This is about **DMC Native Reader**. The engine half of the v2.0 specification (DMC Rengine) is not in this
repository and nothing here speaks for it.

**Decision: not yet.** The candidate builds and passes its tests on GitHub's machines. The specification asks for a run on real
devices by a person, and none is recorded. The owner decides the release.

| | Meaning |
| --- | --- |
| **tests** | run by the automatic tests on that system |
| **started** | the package was installed and started there on GitHub's machines, with our own sample files |
| **builds** | compiled for it, not looked at on a screen |
| **-** | does not apply |

## By requirement

| Requirement | Core | Windows | macOS | Linux | Android | iOS | What is missing |
| --- | --- | --- | --- | --- | --- | --- | --- |
| V2-01 every resource opens | tests | tests | tests | tests | started | started | the whole game folder on each system |
| V2-02 links between resources | tests | tests | tests | tests | builds | builds | a look at every kind of pair in the game folder |
| V2-03 the route of every slot | tests | tests | tests | tests | builds | builds | comparison with the engine |
| V2-04 free camera | tests | tests | tests | tests | started | started | hands on a real touch screen |
| V2-05 a phone as the camera | tests | tests | tests | tests | started | builds | a real phone in a real Wi-Fi, with each system as the host |
| V2-06 open in Blender | tests | tests | tests | tests | started (saves the copy) | builds (saves the copy) | a window of Blender on a Windows PC; a real character looked at by a person |
| V2-07 changes back from Blender | - | - | - | - | - | - | not part of the Reader: it does not write game files |
| V2-08 file check | tests | tests | tests | tests | builds | builds | recorded runs in the game; without them the report says *unknown* |
| V2-10 packages of one commit | - | started | started | started | started | started | installation by a person; update over 1.1.0 |

## Characters in action

Every action of an archive's scripts can be chosen (*Actions*) and plays with the effects the game starts in it, as far as they are known.
Measured on 2026-12-30 on one Linux machine:

| | Actions | Play | Show effects |
| --- | --- | --- | --- |
| Enemies and bosses, 24 archives | 1960 | 1820 | 184 |
| Dante, ten weapons, all 32 motion banks | 769 | 643 | 74 |
| Vergil, three weapons, all 10 motion banks | 628 | 555 | 22 |

The actions that do not play name motions that lie in none of the files the character has. An action without an effect here may have none, or one
that is not known: [what is known and what is not](../research/dmc3-action-effects-v200.md). Nobody has compared it with the running game yet.

## How each part was checked

- **A phone as the camera.** The code was read off the program's own screen by an independent decoder, a real browser with touch
  opened it, was allowed, and turned and zoomed the view; a second browser was refused; the network was cut and came back; both
  sides ended a session. That was one Linux machine talking to itself, not a phone.
- **Blender.** The glTF file was read by a separate program of ours that follows the glTF rules: sizes, joints, weights, textures.
  The program itself compares the exported skeleton with the picture on the screen at three frames of every motion and writes a
  part without bones, and says so, when they differ. Blender 5.3.1 itself opens the sample robot in `.github/workflows/blender.yml`: started by the Reader with its
  window on Linux and macOS, without one on Windows, where a window did not open on that machine without graphics; objects, triangles, bones, textures,
  height and the motion agree.
- **Damaged files.** See [ROBUSTNESS.md](ROBUSTNESS.md).

## For the person who accepts it

On each device: install the package, then

1. open a character, a stage with its `cfg` and one file from inside an archive; read the line that says what it is;
2. play a motion, turn the view, take a picture;
3. *Phone as camera*: scan the code with another phone, allow it, move the view, end it from the phone;
4. on a computer with Blender: *Open in Blender* with a motion on; press play in Blender;
5. close and open the program again.

Write down the system, the device, the package's SHA-256 and what did not work.

The release notes wait in [release-notes](release-notes/README.md).
