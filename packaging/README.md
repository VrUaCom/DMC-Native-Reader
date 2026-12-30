# Installers

One version for every platform: `VERSION`. `.github/workflows/platform-release.yml` builds, installs and starts each
package on GitHub's machines; when `docs/releases/<tag>.md` exists for a platform, it publishes that release.

| Platform | Package | Tag |
|---|---|---|
| Windows x64 | `.exe` installer (Inno Setup, for this user, no admin rights), portable `.zip` | `windows-v<VERSION>` |
| Linux x86_64 | `.AppImage`, `.deb`, `.tar.gz` | `linux-v<VERSION>` |
| macOS 13+ | `.dmg` for Apple silicon and for Intel | `macos-v<VERSION>` |
| iOS 16+ | unsigned `.ipa` | `ios-unsigned-v<VERSION>` |
| Android 8+ | `.apk`, by `android-release.yml` | `android-v<code>-<VERSION>` |

No package holds game files. None is signed with a paid certificate: Windows and macOS warn at the first start, the
`.ipa` has to be signed by its user, the APK carries the repository's test signature.

The notes of a version that is not released yet wait in `docs/v2/release-notes/`; until they stand in `docs/releases/` the
workflows only build, install and start its packages.
