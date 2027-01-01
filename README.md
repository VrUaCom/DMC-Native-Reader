# DMC Native Reader

**DMC Native Reader** is a native 3D model viewer, texture viewer, animation player and game asset inspector for **Devil May Cry 3: Special Edition**, as distributed in **Devil May Cry HD Collection (DMC3 HD)**. It helps modders and researchers open and inspect supported DMC3 resources without editing original game files, using a reusable **C++23** core and canonical DMC Rengine read-side architecture.

![A model in the Reader: files on the left, tools below](docs/guide/pictures/model.png)

**[Guide with pictures](docs/guide/README.md)** · **[Інструкція українською](docs/guide/README.uk.md)** · **[Every tool](docs/guide/TOOLS.md)**

Android, Windows, Linux, macOS and iOS share one C++ core and the same viewing tools. The pictures show sample files of our own, not of the game.

**[GitHub Releases](https://github.com/VrUaCom/DMC-Native-Reader/releases)** · **[Nexus Mods](https://www.nexusmods.com/devilmaycryhdcollection/mods/533)** · **[DMC Modding Hub](https://vruacom.github.io/dmc-rengine-cpp/)** · **[File format capabilities](https://vruacom.github.io/dmc-rengine-cpp/capabilities/)**

## Start with your task

The [DMC Modding Hub](https://vruacom.github.io/dmc-rengine-cpp/) connects the reader to practical, edition-specific workflows:

- [Start modding DMC3 in HD Collection](https://vruacom.github.io/dmc-rengine-cpp/guides/start-modding-dmc3/) — choose the correct edition and prepare your workspace.
- [Extract NBZ resources](https://vruacom.github.io/dmc-rengine-cpp/guides/extract-nbz/) — follow the archive-to-resource workflow before opening a supported leaf file.
- [Open and inspect MOD models](https://vruacom.github.io/dmc-rengine-cpp/guides/inspect-mod/) and [SCM scenes](https://vruacom.github.io/dmc-rengine-cpp/guides/inspect-scm/) — Windows v1.0.0 Preview walkthroughs.
- [Inspect DDS/PTX textures](https://vruacom.github.io/dmc-rengine-cpp/guides/extract-textures/) — understand texture resources and model relationships.

Use [Downloads](https://vruacom.github.io/dmc-rengine-cpp/downloads/) to select an exact public package and [Capabilities](https://vruacom.github.io/dmc-rengine-cpp/capabilities/) to check platform/version limits. Source capabilities, preview packages and device-test builds have separate evidence; an available download is not automatically a stable or device-accepted release.

Native Reader opens supported resources read-only. Since 2.1.0 it reads NBZ volumes in place, so nothing has to be extracted for viewing; it is no unpacker, editor or repacker, and the NBZ guide describes extraction for other tools.

## Download DMC Native Reader

Choose a package for your operating system. Public artifacts, accepted source baselines and device-test builds are not interchangeable.

<!-- BEGIN GENERATED PUBLIC RELEASES -->
| Platform | Most recently published package-bearing tag | Files | Release boundary |
| --- | --- | ---: | --- |
| Android | [android-v162-2.2.0](https://github.com/VrUaCom/DMC-Native-Reader/releases/tag/android-v162-2.2.0) | 1 | Public release; check notes and validation |
| Windows | [windows-v2.2.0](https://github.com/VrUaCom/DMC-Native-Reader/releases/tag/windows-v2.2.0) | 1 | Public release; check notes and validation |
| Linux | [linux-v2.2.0](https://github.com/VrUaCom/DMC-Native-Reader/releases/tag/linux-v2.2.0) | 2 | Public release; check notes and validation |
| iOS | [ios-unsigned-v2.2.0](https://github.com/VrUaCom/DMC-Native-Reader/releases/tag/ios-unsigned-v2.2.0) | 1 | Unsigned; signing required |
| macOS | [macos-v2.2.0](https://github.com/VrUaCom/DMC-Native-Reader/releases/tag/macos-v2.2.0) | 2 | Public release; check notes and validation |
<!-- END GENERATED PUBLIC RELEASES -->

The table is generated from public GitHub release metadata. A tag may contain more than one package; select the exact asset and review its release notes. This is not a stable-release or physical-device acceptance registry.

- Accepted Android v68 / 1.0.41 baseline: [release notes](docs/releases/android-v68-1.0.41.md).
- See [all releases](https://github.com/VrUaCom/DMC-Native-Reader/releases) for exact downloads and available checksums.

## Quick start: open DMC3 game assets

1. Download the package for your system from the table above. The first start is described in the [guide](docs/guide/README.md#1-install-and-open).
2. Take the files from your own copy of Devil May Cry HD Collection. Since 2.1.0 the volume `data/dmc3/DMC3-0.nbz` opens as it is; for older versions follow the [NBZ extraction guide](https://vruacom.github.io/dmc-rengine-cpp/guides/extract-nbz/).
3. Open a file: a whole archive (`pl000.pac`, `st001.pac`, `st001cfg.pac`) or one of the files inside.
4. Read the line that says what it is, and **Info** for the rest.

## What it does

| | |
| --- | --- |
| ![A motion with the skeleton](docs/guide/pictures/motion.png) | **Models and motions.** Characters, enemies and weapons put together from their archives, with textures, shadow, skeleton, hit shapes and their motions. |
| ![A stage](docs/guide/pictures/stage.png) | **Stages.** Walk or fly through them, see their collision, their lights and the places where things happen. |
| ![A stage from above](docs/guide/pictures/stage-flat.png) | **Flat or in space.** The same stage as a map from above. |
| ![Info](docs/guide/pictures/info.png) | **Plain words.** What a file is and what is inside, then everything that was read, explained line by line. |
| ![The photo camera](docs/guide/pictures/camera.png) | **Pictures and video.** A photo camera with a viewfinder, RAW and video with sound. |
| ![A phone as the camera](docs/guide/pictures/phone-camera.png) | **A phone as the camera, Blender.** Scan a code and move the view with your fingers; open a copy of the model, with its skeleton and motion, in Blender. |

It reads and never writes to the files you open; what it does not know it says. What was added after 2.2.0, the current
release, is under *Next* in the [changelog](CHANGELOG.md).

## DMC3 file formats and viewing capabilities

| Resource | Typical inspection workflow |
| --- | --- |
| `.mod` | Interactive 3D model and mesh inspection |
| `.scm` | 3D stage/scene geometry inspection |
| `.dds` | Direct texture preview |
| `.ptx` | Packed texture resources and texture preview |
| `.pac`, `.pnst` | Resource browsing and assembly where supported |
| `.mot` | Motion and animation inspection/playback where supported |
| `.shw`, `.tsc`, `.clt`, `.efm` | Specialized inspection via supported native modules |
| `stNNNcfg.pac`: `POS`, `EVE`, `CAM`, `ITM`, `STE`, `LIG2` | A stage's spawn points, zones, cameras, items, effects and lights in 3D |
| `stNNNcfg.pac`: `EST`, `SEF`, `DCA` | Enemy waves command by command, screen effects, camera flights |
| `HITS` | Stage collision in 3D |
| `EventTbl` | A mission's script in words (checked on a made-up file only) |
| Player archives, slots 9 and 11 | The numbers behind moves, blocking and tricks, by name: Dante and Vergil |
| Effect banks | Effects that play; each record field by field |
| `.nbz` | The game's own volume, opened in place |
| `VAG`, `OGG`, cutscene archives | Sounds; cutscenes with their camera |

[The state of every format](docs/port/FORMATS.md), what is not understood yet included.

## Frequently asked questions

**How do I open DMC3 MOD files?** Open it in DMC Native Reader. The [MOD guide](https://vruacom.github.io/dmc-rengine-cpp/guides/inspect-mod/) explains the workflow. No Blender import is required.

**How do I view DMC3 SCM scenes and PTX textures?** Open a supported SCM or PTX resource in the reader. See the [SCM guide](https://vruacom.github.io/dmc-rengine-cpp/guides/inspect-scm/) and [texture guide](https://vruacom.github.io/dmc-rengine-cpp/guides/extract-textures/).

**Can I play DMC3 animations or browse PAC files?** Yes, on every platform since 1.1.0. The older v1.0.0 packages do not have it.

**Can Native Reader open NBZ archives or edit game files?** It opens them in place (since 2.1.0) and never changes them: it is a read-only viewer and inspector. Extraction is a separate workflow, and editing/repacking belongs to [DMC Rengine](https://github.com/VrUaCom/dmc-rengine-cpp).

**Where can I download DMC Native Reader?** Use the platform-specific [GitHub Releases](https://github.com/VrUaCom/DMC-Native-Reader/releases) or the [Nexus Mods page](https://www.nexusmods.com/devilmaycryhdcollection/mods/533), checking the version and release status.

## Architecture

```text
resource bytes
  -> bounded probe
  -> NativeModuleRegistry
  -> canonical DMC Rengine / native format authority
  -> DMCNativeReader::Core (C++23)
  -> resource session / typed inspection / renderer
  -> platform shell
       -> Android
       -> Windows, Linux
       -> macOS, iOS
```

DMC Native Reader consumes canonical read-side format knowledge from **DMC Rengine** rather than reimplementing format semantics separately in each UI.

## Product boundary

DMC Native Reader is a **reader**, not an editor.

Editing, rebuilding and repacking resources belong to **DMC Rengine** and future authoring tools. Native Reader should not silently become a second writer implementation.

## Naming convention

Use the official product names consistently:

- **Devil May Cry HD Collection** — the collection.
- **Devil May Cry 3: Special Edition** — the game currently targeted by DMC Native Reader.
- **DMC3** — acceptable shorthand after the full game name has already been established.

Do **not** use “Devil May Cry 3 HD Collection” as a product title.

## Platforms

| Platform | Release notes of 2.2.0 |
| --- | --- |
| Android 8+ (arm64) | [v162 / 2.2.0](docs/releases/android-v162-2.2.0.md) |
| Windows 10+ (x64) | [2.2.0](docs/releases/windows-v2.2.0.md) |
| Linux (x86_64) | [2.2.0](docs/releases/linux-v2.2.0.md) |
| macOS 13+ | [2.2.0](docs/releases/macos-v2.2.0.md) |
| iOS 16+ (unsigned) | [2.2.0](docs/releases/ios-unsigned-v2.2.0.md) |
| Blender add-on | [2.2.0](docs/releases/blender-v2.2.0.md) |

2.2.0 is the current release. Each package was built on GitHub's machines; what was checked for it, and what was not, is at
the end of its release notes. None is accepted on a physical device yet.
The accepted Android baseline stays [v68 / 1.0.41](docs/releases/android-v68-1.0.41.md).

## Related project

[DMC Rengine](https://github.com/VrUaCom/dmc-rengine-cpp) provides evidence-first reverse engineering, format research and guarded authoring infrastructure. DMC Native Reader is the standalone viewing and inspection product; the [DMC Modding Hub](https://vruacom.github.io/dmc-rengine-cpp/) connects users to practical guides and downloads.

## Documentation

Start here:

- [Guide with pictures](docs/guide/README.md), [українською](docs/guide/README.uk.md)
- [Every tool and the command line](docs/guide/TOOLS.md)
- [Documentation index](docs/README.md)
- [Current status](docs/STATUS.md)
- [Roadmap](docs/ROADMAP.md)
- [Architecture v2](docs/ARCHITECTURE_V2.md)
- [Release gates](docs/RELEASE_GATES_V1.md)
- [Changelog](CHANGELOG.md)
- [Security policy](SECURITY.md)
- [Contributing](CONTRIBUTING.md)

Versioned research/evidence documents are historical records unless explicitly marked as current.

## Your files

**Work with copies of the game's files, never with the originals, and keep a backup.** Native Reader is made to read and not to change them; still, your files are your responsibility, and the program comes without warranty: [terms of use and disclaimer](TERMS.md) ([українською](TERMS.uk.md)).

## License

MIT. See [LICENSE](LICENSE). Components by others keep their own licences: [NOTICE.md](NOTICE.md).

## Legal

DMC Native Reader is an independent fan-made interoperability, reverse-engineering and modding project. It is not affiliated with, endorsed by, sponsored by, or otherwise associated with Capcom Co., Ltd.

**Devil May Cry**, **Devil May Cry 3: Special Edition**, **Devil May Cry HD Collection** and related trademarks, characters, game data and other intellectual property belong to their respective rights holders.

This repository does not distribute Capcom game archives, proprietary game assets, proprietary source code or game executable binaries.

See [NOTICE.md](NOTICE.md) and [TERMS.md](TERMS.md).
