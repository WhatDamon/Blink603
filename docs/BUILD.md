# Build Blink603

Run the commands from the repository root. Desktop builds require CMake
3.20+, Ninja, pkg-config, a C11/C++17 toolchain, zlib, and SDL3 3.2+.

## macOS

Blink603 targets macOS 12 Monterey or later. Use `xcode-select --install`
if you need Xcode Command Line Tools. Build one architecture per dependency
prefix and build directory.

```sh
brew install cmake ninja pkgconf meson
bash packaging/macos/build-dependencies.sh build-macos-deps
unset PKG_CONFIG_PATH
export PKG_CONFIG_LIBDIR="$PWD/build-macos-deps/prefix/lib/pkgconfig"
cmake --preset release
cmake --build --preset macos-app
open build-release/Blink603.app
```

The private prefix supplies Monterey-compatible libraries. The packaging
target verifies the architecture and minimum macOS version of bundled
binaries and signs the app for local use.

## Linux

```sh
sudo apt install build-essential cmake ninja-build pkg-config zlib1g-dev libsdl3-dev
cmake --preset release
cmake --build --preset release
./build-release/blink603
```

The development package names above are for Debian 13. Add these packages as needed.

| Feature | Debian package |
| --- | --- |
| User-mode NAT | `libslirp-dev` (4.7+) |
| System font fallback | `libpango1.0-dev`, with `fonts-noto-cjk` if needed |
| XDG portal file chooser | `libglib2.0-dev` |

Download the Linux x86_64 desktop archive from the CI run summary. Extract
the whole directory and run `./bin/blink603` from it. Keep `bin/` and
`share/` together so Blink603 can find the bundled Guest Tools disc.
`README.txt` describes the application menu entry and bundled notices.
The default archive uses host libraries and targets Debian 13 with SDL 3.2.
Enable `package_linux_sdl34` when running CI manually to also package
Ubuntu 26.04 with SDL 3.4. Run `ldd ./bin/blink603` to inspect missing libraries.

## Build the Guest Tools ISO

Get `bebox-tools.iso` from the upstream **For BeOS** downloads. Install
Python 3, `bsdtar`, and `patch`, plus `hdiutil` on macOS or `xorriso` on
Linux. Use a new output path. [Upstream download](https://www.bebox-emu.fr/en/download.html)

```sh
python3 tools/guest/build_cd.py bebox-tools.iso Blink603-Guest-Tools.iso
```

To include prebuilt components, compile in a writable directory on BeOS
R4.5.2 PowerPC with its development tools. Copy the indicated ISO sources,
rename the makefile to `Makefile` and any `LINK.H` to `guest_link.h`, then
run `make` for each component.

| Component | ISO source folder | Rename source files | Pass output to the builder |
| --- | --- | --- | --- |
| bbvideo | `SOURCE/BBVIDEO` | `BBVIDEO.C` → `bbvideo.c` | `--bbvideo-binary obj.ppc/bbvideo` |
| Setup | `SOURCE/SETUP` | `SETUP.CPP` → `setup.cpp` | `--setup-binary obj.ppc/Setup` |
| Diagnostics | `SOURCE/DIAGNOSE` | `DIAGNOSE.CPP` → `diagnostics.cpp` | `--diagnostics-binary obj.ppc/Diagnostics` |
| Guest Daemon | `SOURCE/BRIDGE` | `BRIDGE.CPP` → `bridge.cpp`, `LINK.CPP` → `guest_link.cpp` | `--bridge-binary obj.ppc/Bridge` |

Use `--bbvideo-only` to omit the upstream Voodoo archive. Full discs
preserve the archive and its 3dfx Glide and Mesa notices. Use
`--cirrus cirrus4mb.sh` to include the optional R4.5.2 patch on a full disc.

To include the experimental R3 Voodoo binary, copy `SOURCE/VOODOO/R3/THDFX.C`
to a writable directory as `thdfx.c` and build it on BeOS R3 PowerPC:

```sh
lib=/boot/develop/lib/ppc
mwcc -c thdfx.c -I- -I. -O2 -o thdfx.o
mwldppc -o thdfx thdfx.o -nodefaults -export all -G "$lib/glue-noinit.a" "$lib/_KERNEL_"
```

Pass the result to the ISO builder with `--r3-voodoo-binary /path/to/thdfx`.
Without a prebuilt driver the R3 installer uses the guest's Metrowerks tools.

## Build desktop distribution packages

Use an ISO approved for redistribution and its accompanying notices. Prepare
the disc with the prebuilt Setup, Diagnostics, Guest Daemon, and bbvideo
components. Set the version to the value in `VERSION.TXT` on the disc.

```sh
cmake --preset release \
  -DBLINK603_GUEST_TOOLS_ISO=/path/to/Blink603-Guest-Tools.iso \
  -DBLINK603_GUEST_TOOLS_VERSION=1.2.0 \
  -DBLINK603_GUEST_TOOLS_NOTICES=/path/to/NOTICE.txt \
  -DBLINK603_GUEST_TOOLS_SHA256=EXPECTED_SHA256
```

On Linux, run `cmake --build --preset release --target linux_package`.
The resulting tar.gz in `build-release/` contains the executable, ISO,
desktop entry, application icon, and legal files. On macOS, build
`macos_app` to embed the ISO in `Contents/Resources/GuestTools/`.

Set these repository variables to enable distribution from the main branch
in Actions.

| Repository variable | Manual CI input | Value |
| --- | --- | --- |
| `BLINK603_GUEST_TOOLS_URL` | `guest_tools_url` | HTTPS URL of the approved ISO |
| `BLINK603_GUEST_TOOLS_VERSION` | `guest_tools_version` | Version from the disc |
| `BLINK603_GUEST_TOOLS_SHA256` | `guest_tools_sha256` | Expected ISO digest |
| `BLINK603_GUEST_TOOLS_NOTICES_URL` | `guest_tools_notices_url` | HTTPS URL of the distribution notice |

On a manual run, supply all four inputs to override the repository defaults.
CI verifies the disc once, passes it to both platforms, and checks that the
archives contain the same ISO and notices. The run summary lists the disc
version and digest. Missing or invalid inputs fail the distribution job.
Pull requests without a configured disc still run source and packaging tests.

## Development builds and tests

Install Python 3.8+ for the integration tests.

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

Use `-L unit` to select native tests or `-R '<regex>'` to select by name.
Use the `headless` preset to build without desktop dependencies or
`sanitized` with Clang for AddressSanitizer and UndefinedBehaviorSanitizer.
On Linux, X11 checks need X11 development files, Xvfb, xauth, and xdotool.
Use `-L x11` for the file picker and instance manager tests. The fullscreen
media check also needs Openbox and xprop.

For a repeatable PowerPC run, use `-headless -nosound -seconds 30` with a
fixed machine configuration and a fresh copy of the same boot disk. Add
`-stats-json` to print one JSON object alongside the normal log. Compare
`host_ms` and `speed_ratio` for the same emulated duration. The `cpu0` and
`cpu1` fields count instructions separately. `clocks` measures machine time.
Use `-stoponcpu1fault` to exit with an error on the first unhandled CPU1
instruction.

To measure repeatability with an installed R4.5.2 disk, run the desktop
check multiple times. Each run starts from a fresh copy, uses the same
guest clock and input schedule, and verifies both processors and the desktop
before reporting median host time and emulation speed.

```sh
python3 tests/integration/desktop_boot_test.py build/blink603 /path/to/disk.img config --repeat 3
```

To run media checks, use disposable copies of installed guest disks.

| Guest | Media option | CTest selector |
| --- | --- | --- |
| BeOS DR8 | CMake `-DBLINK603_DR8_TEST_DISK=/path/to/disk.img` and `-DBLINK603_DR8_TEST_ROM=/path/to/roms` with a [stock DR8 development installation](GUEST-TOOLS.md#beos-dr8) | `-R '^dr8_tools$'` |
| BeOS R3 PowerPC | CMake `-DBLINK603_R3_TEST_DISK=/path/to/disk.img` (fresh installation) | `-R '^desktop_r3$'` |
| BeOS R4 PowerPC | CMake `-DBLINK603_R4_TEST_DISK=/path/to/disk.img` and full Guest Tools ISO | `-R '^voodoo_guest_.*_r4$'` |
| BeOS R4.5.2 PowerPC | CMake `-DBLINK603_TEST_DISK=/path/to/disk.img` | `-L media` |
| BeOS R5.0.3 PowerPC | CMake `-DBLINK603_R503_TEST_DISK=/path/to/disk.img` | `-R '^desktop_r503$'` |
| Hobbit | Environment `BLINK603_HOBBIT_TEST_DISK=/path/to/disk.img` | `-R '^hobbit$'` |

For a private regression run, export the CMake media options above as
environment variables with absolute paths. Set `BLINK603_TEST_DISK` first.
Run `python3 tools/test_media.py` to build and test in a temporary directory.
The script copies writable images and uses a temporary instance library.
The R5.0.3 Guest Daemon test also needs the R4.5.2 disk with its PowerPC
development tools and the full Guest Tools ISO. It compiles a clipboard
client in R4.5.2, then checks UTF-8 exchange and shutdown in R5.0.3 over
a private serial connection.

For weekly or manual runs, provide those environment variables on a
dedicated self-hosted runner with the build and test dependencies. Keep
media outside the checkout. Set the repository variable
`BLINK603_MEDIA_RUNNER` to the runner's unique label. The private workflow
runs only on the default branch and skips the job when that variable is
unset. Use a runner isolated from pull request jobs.

To check Voodoo Graphics on R4, R4.5.2 or R5.0.3, point `BLINK603_VOODOO_TEST_ISO` at a full Guest
Tools disc and set the disk option for each BeOS release you want to test.
Use a guest disk with the stock Bootscript and no Voodoo driver installed.
Run `ctest --preset dev -R '^voodoo_guest_'`. The checks cover Glide clear
and texture rendering, desktop recovery with `glidereset` after a forced
application exit, and Mesa animation across suspend and resume.

For the experimental R3 PowerPC driver, configure with the full Guest Tools
ISO and the original R3 hybrid CD. The host needs `bsdtar` and either
`hdiutil` on macOS or `xorriso` on Linux.

```sh
cmake --preset dev -DBLINK603_R3_TEST_CD=/path/to/BeOS_3.iso \
  -DBLINK603_R3_TEST_ROM=/path/to/bebox \
  -DBLINK603_VOODOO_TEST_ISO=/path/to/Blink603-Guest-Tools.iso
cmake --build --preset dev
ctest --preset dev -R '^voodoo_r3_' --output-on-failure
```

Each test extracts a writable PPC volume and the R3 boot main from the CD,
boots with the BeBox firmware, and runs the checkout's installer with the
R3 driver source and the disc's Voodoo archive. After reboot it checks
exclusive access, ioctl buffers, Glide clear and texture pixels, device
reuse after a forced exit, and removal. The tests exercise
one and two TMUs in separate temporary guests.

## Troubleshooting

- Check CMake's configure output for the desktop and optional backends.
  For a headless build or missing SDL, run `pkg-config --exists 'sdl3 >= 3.2'`.
  For macOS packaging or NAT, also check `pkg-config --exists 'slirp >= 4.7'`.
- For a macOS bundle dependency error, check `pkg-config --variable=libdir sdl3`
  and confirm that build and packaging use the same private prefix.
  If the SDK is missing, check `xcode-select -p` and
  `xcrun --sdk macosx --show-sdk-path`.
- After changing toolchains or dependency locations, configure a fresh build
  directory with `cmake --preset release -B build-clean`. Run
  `cmake --build build-clean` on Linux or
  `cmake --build build-clean --target macos_app` on macOS.
- Use `blink603 --version` to identify the build. Git builds include the
  source commit and append `.dirty` when tracked files have local edits.

## Video diagnostics

Launch from a terminal with `BLINK603_VIDEO_DIAGNOSTICS=1` to print frame,
hidden-window, and input timing statistics on exit. Dispatch time runs from
the SDL event timestamp to the guest input handler. Submit time runs from
the oldest input waiting for a frame to the return from SDL's present call.
Both are software measurements in milliseconds.
