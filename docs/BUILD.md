# Build Blink603

Get a copy of the Blink603 source tree and open a terminal in the directory
that contains `CMakeLists.txt` and `CMakePresets.json`. A desktop build uses a
C11 and C++17 toolchain, CMake 3.20 or later, Ninja, pkg-config, zlib, and SDL2
development files.

## macOS

Install Xcode Command Line Tools if you need a compiler and macOS SDK.
The SDK supplies zlib.

```sh
xcode-select --install
```

With Homebrew, install the remaining build tools and libraries. The app bundle
build requires libslirp 4.7 or later. Homebrew’s `sdl2-compat` formula provides
the SDL2 API and pulls in SDL3.

```sh
brew install cmake ninja pkgconf sdl2-compat libslirp
cmake --preset release
cmake --build --preset macos-app
open build-release/Blink603.app
```

The packaging target collects the runtime libraries and signs the resulting
app bundle for local use.

## Linux

On Debian 13, install the compiler, build tools, and development packages.

```sh
sudo apt update
sudo apt install build-essential cmake ninja-build pkg-config zlib1g-dev libsdl2-dev
```

For user-mode NAT, add libslirp 4.7 or later. For the native file picker,
add GIO development files and run Blink603 in a desktop session with an XDG
Desktop Portal file chooser backend. The Debian development packages are
`libslirp-dev` and `libglib2.0-dev`, respectively.

```sh
cmake --preset release
cmake --build --preset release
./build-release/blink603
```

## Troubleshooting

### CMake reports a headless build or the macOS app target fails

Install or expose the SDL2 development files to pkg-config, then rerun
`cmake --preset release`. From the same terminal, check that
`pkg-config --modversion sdl2` prints a version. For the macOS app bundle or
user-mode NAT, check that `pkg-config --exists 'slirp >= 4.7'` succeeds.
If you installed a dependency in a custom prefix, add the directory containing
its `.pc` file to `PKG_CONFIG_PATH` before configuring.

### The compiler or zlib is missing

On Linux, install your distribution’s C and C++ toolchain and zlib
development package. On macOS, check the selected toolchain with
`xcode-select -p` and the SDK with `xcrun --sdk macosx --show-sdk-path`.
Keep the toolchain and installed libraries on the same architecture,
especially on Apple Silicon when using a terminal under Rosetta.

### The macOS packager cannot find `libSDL3.dylib`

Install SDL3 with `brew install sdl3` when using `sdl2-compat`.
Check that `pkg-config --variable=libdir sdl3` points to the directory that
contains `libSDL3.dylib`, then rerun the release configure and app build
commands.

### CMake keeps using an old compiler or dependency path

Configure into a fresh build directory after changing toolchains or
dependency prefixes.

```sh
cmake --preset release -B build-clean
cmake --build build-clean
```

On macOS, build the app bundle with
`cmake --build build-clean --target macos_app`. The output is
`build-clean/Blink603.app`.
