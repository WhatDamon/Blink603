# Build Blink603

Get a copy of the Blink603 source tree and open a terminal in the directory
that contains `CMakeLists.txt` and `CMakePresets.json`. A desktop build uses a
C11 and C++17 toolchain, CMake 3.20 or later, Ninja, pkg-config, zlib, and SDL3
3.2 or later development files.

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
sudo apt install build-essential cmake ninja-build pkg-config zlib1g-dev libsdl3-dev
```

For user-mode NAT, add libslirp 4.7 or later (`libslirp-dev` on Debian).
Install `libpango1.0-dev` to enable system font fallback in the SDL interface.
Install `fonts-noto-cjk` if the system lacks Chinese, Japanese, or Korean fonts.

Build with GIO development files (`libglib2.0-dev`) to use the XDG Desktop
Portal file chooser when the desktop provides one. If the portal is
unavailable, Blink603 tries the SDL3 native picker through Zenity when it is
installed, then uses the built-in file browser.

```sh
cmake --preset release
cmake --build --preset release
./build-release/blink603
```

The Linux CI archive is built on Debian 13 with glibc 2.41 and SDL 3.2.
It includes the executable and license notices. The executable loads its
shared libraries from the host. Build from source for a distribution with
an older glibc. Run `ldd ./blink603` in the extracted archive on the target
system to check for missing libraries.

## Include a Guest Tools ISO in a release package

Configure the release with an ISO approved for redistribution, its version,
and the accompanying notices. Replace `EXPECTED_SHA256` with the image checksum.

```sh
cmake --preset release \
  -DBLINK603_GUEST_TOOLS_ISO=/path/to/Blink603-Guest-Tools.iso \
  -DBLINK603_GUEST_TOOLS_VERSION=1.0.0 \
  -DBLINK603_GUEST_TOOLS_NOTICES=/path/to/NOTICE.txt \
  -DBLINK603_GUEST_TOOLS_SHA256=EXPECTED_SHA256
```

On macOS, run `cmake --build --preset macos-app` to include the ISO in
`Blink603.app/Contents/Resources/GuestTools/` before signing. On Linux, run
`cmake --build --preset release --target guest_tools_resources` and archive
`share/blink603/guest-tools/` alongside the executable. Both layouts contain
`Blink603-Guest-Tools.iso`, `manifest.txt` with its version and SHA-256, and
`NOTICE.txt`. Leave the four variables empty for a package without the ISO.
The GitHub Actions workflow accepts the corresponding HTTPS URLs, version,
and checksum when started manually.

## Video diagnostics

Set `BLINK603_VIDEO_DIAGNOSTICS=1` when launching an instance from a terminal
to record submitted frames, hidden-window skips, and input timing on exit.
The dispatch mean measures the time from SDL's event timestamp to delivery
to the guest input handler. The submit mean measures the time from the oldest
input waiting for a frame to the return from SDL's presentation call.
Both times are software measurements in milliseconds.

## Development builds and tests

Run the development suite from the repository root with Python 3.8 or later
available for the integration tests.

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

Use `ctest --preset dev -L unit` for native tests or `ctest --preset dev -R '<name>'`
to select tests by name. To verify the headless build without SDL, libslirp, or
GIO, use the same three commands with the `headless` preset. Use the
`sanitized` preset with Clang to run the headless suite with AddressSanitizer
and UndefinedBehaviorSanitizer.

On Linux, install libX11 development files, Xvfb, xauth, and xdotool to run
the offline instance manager test with `ctest --preset dev -L x11`. It uses a
synthetic boot volume.

To add the PowerPC media tests, configure with
`cmake --preset dev -DBLINK603_TEST_DISK=/path/to/beos.img` and run
`ctest --preset dev -L media` after building. Use a disposable copy of any
writable guest image. The Linux X11 tests require Xvfb, xauth, and xdotool.
Install Openbox and xprop (`x11-utils` on Debian) for the hardware settings
test, which exercises fullscreen through an X11 window manager.

To add the BeOS R5.0.3 PowerPC desktop smoke test, configure with
`cmake --preset dev -DBLINK603_R503_TEST_DISK=/path/to/installed-r503.img`.
Run `ctest --preset dev -R '^desktop_r503$'` after building. CTest copies the
installed disk before starting the guest. Either media selector can be
cleared by setting its CMake variable to an empty string.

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

Install or expose SDL3 3.2 or later development files to pkg-config, then
rerun `cmake --preset release`. From the same terminal, check that
`pkg-config --exists "sdl3 >= 3.2"` succeeds. For the macOS app bundle or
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
`lib` directory and that its SDL3 dylib is present. If packaging reports that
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
