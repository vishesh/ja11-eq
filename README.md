# JA11 EQ

An offline parametric EQ editor for the FiiO / JadeAudio JA11 USB DAC.

## Compatibility

Targets macOS, Windows and Linux. Supports one JA11 at a time in UAC 1.0 or 2.0 mode with firmware 1.9 or later. Linux requires read/write access to the DAC’s hidraw interface. [JA11 protocol](https://github.com/Cyfine/ja11-web-control/blob/main/PROTOCOL.md)

## Installation

For prebuilt packages, open a successful [Build JA11 EQ run](https://github.com/vishesh/ja11-eq/actions/workflows/build.yml) and download the artifact for your platform.

- **macOS on Apple silicon** — Unzip the app and move it to Applications. The build is ad hoc signed and has no Apple notarization.
- **Linux x64** — Extract the archive under `~/.local`. The Ubuntu 24.04 build uses the system wxGTK 3.2, hidapi-hidraw and libcurl libraries.
- **Windows x64** — Extract the ZIP and run `bin/JA11 EQ.exe` with the included DLLs beside it.

### Building from source

**macOS.** With Xcode Command Line Tools and Homebrew installed, build the app and move `dist/JA11 EQ.app` to Applications.

```sh
brew install cmake wxwidgets@3.2 hidapi
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DwxWidgets_CONFIG_EXECUTABLE="$(brew --prefix wxwidgets@3.2)/bin/wx-config-3.2"
cmake --build build --parallel
cmake --install build --prefix "$PWD/dist"
```

**Linux.** On Ubuntu 24.04 or later, build and install for the current user.

```sh
sudo apt install build-essential cmake pkg-config libwxgtk3.2-dev libhidapi-dev libcurl4-openssl-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
cmake --install build --prefix "$HOME/.local"
```

**Windows.** From a Visual Studio 2022 x64 developer PowerShell with CMake and vcpkg installed, run the following. Keep the DLLs beside `build/Release/JA11 EQ.exe`.

```powershell
& "$env:VCPKG_ROOT/vcpkg.exe" install wxwidgets:x64-windows hidapi:x64-windows "curl[schannel]:x64-windows"
cmake -S . -B build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build --config Release
```

## Code layout

`src/app.cpp` starts wxWidgets and opens the editor. The editor keeps a draft in memory. Applying it writes to User 1 and checks the settings read back from the DAC.

| Directory | What lives here |
| --- | --- |
| `src/ui/` | `editor.cpp` handles commands and draft state. `editor_layout.cpp` builds the controls. `graph.cpp` and `autoeq_dialog.cpp` handle graph interactions and previews. |
| `src/eq/` | `preset.hpp` defines the five bands, preamp, units and limits. `preset.cpp` reads and writes preset text. `biquad.hpp` computes filter responses. |
| `src/autoeq/` | `catalog.cpp` downloads and caches responses. `measurement.cpp` parses the data. `fit.cpp` fits the five filters and calculates preamp headroom. |
| `src/device/` | `protocol.cpp` encodes and verifies JA11 reports. `device.cpp` handles HID access and runs USB jobs on one worker thread. |
| `src/storage/` | Preset files, folder preferences, sidebar entries and shared text file I/O. |

After building, run `ctest --test-dir build -C Release --output-on-failure`. The tests run offline without a DAC. They use an in-memory device for protocol checks and temporary files for the preset library and AutoEq cache.

## License

JA11 EQ is released under the [BSD 3-Clause License](LICENSE). Third-party libraries and downloaded headphone measurements retain their respective licenses.
