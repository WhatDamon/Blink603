# Build Blink603

Get a copy of the Blink603 source tree and open a terminal in the directory
that contains `CMakeLists.txt` and `CMakePresets.json`. A desktop build uses a
C11 and C++17 toolchain, CMake 3.20 or later, Ninja, pkg-config, zlib, and SDL2
development files.

## macOS

The macOS app targets macOS 12 Monterey or later. CI produces separate
Apple Silicon (`arm64`) and Intel (`x86_64`) archives.
On the build host, install Xcode Command Line Tools if you need a compiler and
macOS SDK. The SDK supplies zlib.

```sh
xcode-select --install
```

Install the build tools, then use the same dependency build as CI. It builds
SDL and the NAT libraries for Monterey in a private prefix. The initial build
downloads the dependency sources.

```sh
brew install cmake ninja pkgconf meson
bash packaging/macos/build-dependencies.sh build-macos-deps
unset PKG_CONFIG_PATH
export PKG_CONFIG_LIBDIR="$PWD/build-macos-deps/prefix/lib/pkgconfig"
cmake --preset release
cmake --build --preset macos-app
open build-release/Blink603.app
```

Build with tools and libraries that match the architecture of your terminal.
Use a separate dependency prefix and build directory for each architecture.
The packaging target checks that every packaged binary supports the app's
architecture and minimum macOS version, then signs the bundle for local use.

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

## Build versions

The base version comes from `project(VERSION …)` in `CMakeLists.txt`.
`blink603 --version` prints the same full version shown in About and used in
CI archive names.

| Build source | Example |
| --- | --- |
| Git checkout | `0.1.0+g0123456789ab` |
| Pull request | `0.1.0+pr.42.g0123456789ab` |
| Git checkout with modified tracked files | `0.1.0+g0123456789ab.dirty` |
| Source archive without Git metadata | `0.1.0+source` |

The hash identifies the commit actually built. For GitHub pull request
checks, that is the checked-out merge commit. CI sets the macOS bundle build
number to the workflow run number and attempt (for example, `120.2`). The
numeric bundle build number defaults to `1` locally.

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

Check that `pkg-config --variable=libdir sdl3` points to the private prefix's
`lib` directory and that it contains `libSDL3.dylib`. If packaging reports that
a library requires a newer macOS version, check that pkg-config and CMake
are both using the private prefix. Reconfigure in a fresh build directory
after switching prefixes.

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
