# Notice

DMC Native Reader is an independent, fan-made interoperability, reverse-engineering and modding tool.

The project currently targets resource data from **Devil May Cry 3: Special Edition** as distributed in **Devil May Cry HD Collection**.

It is not affiliated with, endorsed by, sponsored by, or otherwise associated with Capcom Co., Ltd.

“Devil May Cry”, “Devil May Cry 3: Special Edition”, “Devil May Cry HD Collection” and related names, logos, characters, game data and other intellectual property belong to their respective rights holders.

This repository does not include Capcom game archives, proprietary game assets, proprietary source code, or game executable binaries.

The project is designed to operate on files supplied by the user from legitimately obtained game installations or modding workflows.

Reverse-engineering claims in this project are intentionally scoped by evidence. A recognized format name does not imply that every binary field or original-runtime behavior has been recovered.

Repository visibility by itself does not grant rights to Capcom intellectual property or to third-party components. Refer to the licensing and third-party notices shipped with the relevant source component or release artifact.

For naming consistency in project documentation:

- **Devil May Cry HD Collection** is the collection title.
- **Devil May Cry 3: Special Edition** is the game title.
- **DMC3** may be used as shorthand after the full title has been established.
- “Devil May Cry 3 HD Collection” is not used as a product title.

## Licence of this project

The code of DMC Native Reader is under the MIT License (`LICENSE`). It covers neither the game's files nor the components below.

## Third-party components

- **stb_vorbis** (`app/src/main/cpp/third_party/stb_vorbis`): public domain
  or MIT, Sean Barrett. Ogg Vorbis decoding.
- **FFmpeg** 7.1.1 (`app/src/main/cpp/third_party/ffmpeg/README.md`): LGPL
  2.1 or later, fetched from ffmpeg.org at build time and linked statically
  in a minimal configuration (ASF demuxer, Windows Media decoders). Movie
  decoding. Its source is the unmodified release tarball named there.
- **Noto Sans CJK** glyph pictures
  (`app/src/main/cpp/third_party/noto_text/README.md`): (c) 2014-2021 Adobe,
  SIL Open Font License 1.1. Japanese, Chinese and accented texts on the
  picture cards and in the desktop shell.
