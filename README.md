# JA11 EQ

An offline parametric EQ editor for the FiiO / JadeAudio JA11 USB DAC.

## Compatibility

JA11 EQ supports one DAC at a time in either UAC 1.0 or UAC 2.0 mode. It requires firmware 1.9 or later.

- macOS (Apple silicon)
- Windows (x64)
- Linux (x86-64, requires read/write access to the DAC’s `hidraw` device)

[JA11 protocol reference](https://github.com/Cyfine/ja11-web-control/blob/main/PROTOCOL.md)

## Installation

[Prebuilt Packages](https://github.com/vishesh/ja11-eq/actions/workflows/build.yml)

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
& "$env:VCPKG_ROOT/vcpkg.exe" install wxwidgets:x64-windows hidapi:x64-windows curl:x64-windows
cmake -S . -B build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build --config Release
```

## License

JA11 EQ is released under the [BSD 3-Clause License](LICENSE). Third-party libraries and downloaded headphone measurements retain their respective licenses.
