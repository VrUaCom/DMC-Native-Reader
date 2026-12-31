# DMC Native Reader for Blender — v2.1.2

<!-- prerelease -->
**A version for testing.** The add-on itself is as in 2.0.4; its core is the one of Reader 2.1.2: archives with effects import much faster.

Blender 3.6 or newer on Windows (x64), macOS 13 or newer (Apple silicon and Intel) and Linux (x64).

**Install:** download `DMC-Native-Reader-Blender-v2.1.2.zip`, leave it packed, then in Blender *Edit → Preferences → Add-ons → Install from
Disk…*, choose it and switch **DMC Native Reader** on.

## What it does

- **A phone or tablet in your hand is the scene's camera.** *3D view → sidebar (N) → DMC → Show a code*, scan it, choose *In my hand, with
  the Reader app* and press **Allow** in Blender. The phone needs DMC Native Reader 2.0.4 or newer for Android and the same Wi-Fi; it shows the 3D view's
  picture through the camera. Any scene will do, not only DMC models.
- **⏺ on the phone** plays the scene and keeps the camera's way as a new action, *DMC take*; the ones before stay in the file. **📷** saves
  the view on the phone at the render's size, shaded as the 3D view is, not by the renderer.
- *1 m walked* in the panel fits the scene's scale.
- **File → Import → DMC file**: a `.pac`, `.mod` or `.scm` of your own copy of the game into the scene that is open: objects, UV, textures,
  skeleton and weights. Motions come through *Open in Blender…* of the Reader itself.

## Checked

In Blender on Windows, macOS and Linux: loaded, a model imported, a stand-in for the phone joined and moved the camera; on macOS and
Linux with a window also the picture, the photo and a take. Not yet with a real phone.

The add-on holds no game files. The picture travels through your own Wi-Fi without encryption, only while a session is on. Not affiliated with Capcom.
