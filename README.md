# Blink603

![Blink603 Instance Manager](./assets/screenshots/manager.png)

Blink603 is a desktop BeBox emulator for macOS and Linux. It emulates the
dual-processor PowerPC BeBox 603/66 and 603e/133, as well as the earlier
AT&T Hobbit prototype. The built-in instance manager keeps each guest’s
hardware settings and disks together.

- Create an instance from a BeOS installation disc or import an existing system disk.
- Configure PowerPC graphics with Cirrus, S3 Vision864, or bbvideo, plus optional 3dfx Voodoo acceleration.
- Mount floppy and optical media, including multi-track BIN/CUE discs.
- Suspend and resume PowerPC instances. Configure shared folders, networking, and serial ports for guests that use them.

## Quick Start

Build from the repository root with **CMake 3.20 or later**, **Ninja**,
**pkg-config**, a **C11/C++17 toolchain**, **zlib**, and the **SDL2 development
files**. Install **libslirp 4.7 or later** to build the macOS app bundle or use
user-mode NAT on either platform.

### macOS

The Apple Silicon and Intel builds target macOS 12 Monterey or later. Use the
dependency setup in the [build guide](docs/BUILD.md) before configuring.

```sh
cmake --preset release
cmake --build --preset macos-app
open build-release/Blink603.app
```

### Linux

```sh
cmake --preset release
cmake --build --preset release
./build-release/blink603
```

### Create an instance

1. Open the instance manager and choose **New…**.
2. Choose **Install from CD** for an ISO or CUE image. Blink603 creates a blank
   virtual hard disk and mounts the disc from its current location. Choose
   **Import system disk** to copy an existing system disk into the instance folder.
   You can cancel the copy before the instance is added to the library.
3. Edit the suggested name if needed. Choose **Create & Boot Installer** for a
   disc or **Import & Start** for a system disk. **Create only** adds the
   instance to the library for later. With an installation disc, install BeOS
   onto the virtual hard disk from inside the guest.

If built-in boot cannot verify a readable PowerPC image, Blink603 can pass
it to BeBox firmware at boot. Set the folder containing `bootnub.rom` and
`bootmain.rom` in Preferences or select it under **Advanced settings**.
For BeOS DR6, use BeBox 1.1d7 firmware and choose **S3 Vision864**.
For a **Hobbit** instance, choose **Hobbit** under **Machine model** and
supply a raw Hobbit system disk.

Click inside the guest display to capture the mouse. Release it with
**Control + F12** on macOS or **Right Ctrl + F12** on Linux.

## Instance Library

Use **Library** in the manager’s status bar to view or change the library
location. Blink603 uses these directories by default.

- **macOS** `~/Library/Application Support/Blink603/Instances`
- **Linux** `$XDG_DATA_HOME/blink603/instances` or `~/.local/share/blink603/instances` when `XDG_DATA_HOME` is unset.

Each instance folder contains its configuration, managed disk, and any saved
NVRAM or suspend state. After closing an instance, you can move its folder to
another library. Keep external media and shared folders at the paths recorded
in the instance, or update their paths in **Settings…**.

## Documentation

- [Build from source](docs/BUILD.md)
- [BeOS guest tools](docs/GUEST-TOOLS.md)
- [Acknowledgements and references](docs/ACKNOWLEDGEMENTS.md)

## License

Blink603’s original code is available under the [MIT License](LICENSE).

Blink603 is an independent project unaffiliated with Be, Inc.
