# DMC Native Reader for Linux

A native Linux desktop application and companion CLI for Devil May Cry game resource formats (PAC archives, MOD models, SCM models, DDS/PTX textures, MOT animations, and stage collision), powered by the portable C++23 core (`DMCNativeReader::Core` / `capi/include/dmc_reader.h`).

This brings native Linux desktop capabilities to full feature parity with macOS, Windows, and Android.

---

## 1. Prerequisites and Installation

The Linux desktop application uses standard **X11 (Xlib / XShm / XPutImage)** for zero-dependency universal Linux compatibility across all distributions, desktop environments, and Xwayland.

### Ubuntu / Debian / Linux Mint / Pop!_OS
```sh
sudo apt update
sudo apt install build-essential cmake libx11-dev libxext-dev libegl-dev libgles-dev
```

### Fedora / RHEL / AlmaLinux / Rocky Linux
```sh
sudo dnf install gcc-c++ cmake libX11-devel libXext-devel mesa-libEGL-devel mesa-libGLES-devel
```

### Arch Linux / Manjaro
```sh
sudo pacman -S base-devel cmake libx11 libxext libglvnd
```

### Optional GUI File Dialog Helpers
The shell integrates with standard Linux desktop file pickers when opening files via the GUI `[ OPEN ]` button:
```sh
# On GNOME / XFCE / MATE / Cinnamon:
sudo apt install zenity

# On KDE Plasma:
sudo apt install kdialog
```
*(If neither is installed, files can be passed via command-line arguments: `dmc_native_reader_linux <path>`)*.

---

## 2. Build and Run

A helper script is provided:

```sh
# Build release binaries in linux/.build/bin:
linux/build-linux.sh

# Build and launch the desktop viewer:
linux/build-linux.sh --run

# Open a specific file directly:
linux/build-linux.sh --run path/to/pl000.pac

# Run tests:
linux/build-linux.sh --test
```

### Manual CMake Build

```sh
cmake -S app/src/main/cpp -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target dmc_native_reader_linux dmc_native_reader_cli -j$(nproc)

# Binaries:
#   build/dmc_native_reader_linux  (Desktop viewer)
#   build/dmc_native_reader_cli    (Headless CLI companion)
```

### Verification & Smoke Testing
Mirroring `tools/emulator_smoke.sh` for Android, Linux includes an automated smoke verification suite:

```sh
# Run automated smoke test over repository assets:
linux/linux_smoke.sh

# Run smoke test on a specific folder with game assets:
linux/linux_smoke.sh path/to/game/files
```

### Desktop Integration & File Associations
Register the desktop launcher and DMC MIME type associations (`.pac`, `.mod`, `.scm`, `.ptx`, `.mot`) for your desktop user without root privileges:

```sh
# Install .desktop launcher and MIME associations:
linux/register-desktop.sh

# Uninstall:
linux/register-desktop.sh --remove
```

### Standalone AppImage Packaging
Build a self-contained, portable `DMC_Native_Reader-x86_64.AppImage` bundle that runs with a double-click on any Linux distribution (Ubuntu, Fedora, Arch, Debian, openSUSE) without installing dependencies:

```sh
# Package release binaries into standalone AppImage:
linux/package-appimage.sh

# Package existing binaries into AppDir and AppImage:
linux/package-appimage.sh --no-build

# Only assemble AppDir structure:
linux/package-appimage.sh --appdir-only
```

The resulting package will be in `dist/DMC_Native_Reader-x86_64.AppImage` (or `dist/DMC_Native_Reader-x86_64.tar.gz` portable archive).
You can run it directly:
```sh
chmod +x dist/DMC_Native_Reader-x86_64.AppImage
./dist/DMC_Native_Reader-x86_64.AppImage path/to/pl000.pac
```
To run the headless CLI companion via AppImage:
```sh
./dist/DMC_Native_Reader-x86_64.AppImage --cli inspect path/to/pl000.pac
```

---

## 3. The desktop viewer (`dmc_native_reader_linux`)

One shell over the C API, shared with Windows (`app/src/main/cpp/desktop/`); only
`host_x11.cpp` is Linux's own. What it does and what is still missing next to Android
and macOS: [`docs/port/V2_PARITY.md`](../docs/port/V2_PARITY.md).

- Toolbar: Back, Open, Model, Scene, Inspect, Camera, Textures, Settings, Info.
- Left column: the files inside the opened archive. Bottom strip: its motions and scripts.
- Mouse: left drag turns, right (or Ctrl + left) twists, middle (or Shift + left) pans,
  the wheel zooms, Ctrl + wheel moves the camera; a click picks, a long press opens a card.
- Keys: Settings > Mouse and keys. They work on a Cyrillic layout too.
- Drop a file on the window to open it; a PNG or DDS on a row of Textures shows it on the model.
- File dialogs: zenity or kdialog; without them the shell lists folders itself.
- Sound: pw-play, paplay or aplay, whichever is found first.
- Dense screens: whole-number scaling from `Xft.dpi`; `DMC_SCALE=2` overrides it.
- Frames are drawn by the core on the CPU. There is no GPU path on Linux yet.
- Original files are never written to.

## 4. Headless CLI Companion (`dmc_native_reader_cli`)

A portable command-line tool for automated inspection, validation, batch analysis, PNG export, and benchmarking without an X11 server:

```sh
# General inspection summary:
dmc_native_reader_cli inspect <file>

# Specific inspection topics (uv, mesh, hierarchy):
dmc_native_reader_cli inspect <file> uv
dmc_native_reader_cli inspect <file> mesh
dmc_native_reader_cli inspect <file> hierarchy

# JSON report output:
dmc_native_reader_cli report <file> --json output.json

# Recursive directory scan for DMC game assets:
dmc_native_reader_cli workspace-scan <folder> --json scan.json

# Render and export to PNG image:
dmc_native_reader_cli export <file> output.png

# Run 10-second core renderer benchmark:
dmc_native_reader_cli benchmark <file> 10
```

---

## 5. Architecture & Portability

- **Zero-Dependency Software Blitting**: Renders framebuffers directly into X11 TrueColor visuals using `XPutImage` and optional `XShmPutImage` shared memory extensions.
- **Embedded Crisp Font**: Built-in 8x12 pixel font ensures razor-sharp, pixel-perfect text independent of system font packages.
- **Extensible GPU Context**: Includes `HostContext` hooks allowing seamless integration of hardware EGL/GLES contexts.
- **Standard C++23**: Pure standard C++23, clean compilation, and zero `<windows.h>` dependencies.
