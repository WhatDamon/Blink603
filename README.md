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
**pkg-config**, a **C11/C++17 toolchain**, **zlib**, and development files for
**SDL3 3.2 or later**. Install **libslirp 4.7 or later** to build the macOS app
bundle or use user-mode NAT on either platform.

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

### Guest display scaling

Use **Instance Settings → Display** to save the sizing mode and Fit filter.
In the running window, open the machine menu and choose **Display** to
change sizing immediately. **Fit to Window**
keeps the aspect ratio. **Integer Scale** uses the largest whole-number
multiple of the guest pixels. **Original Pixels (1x)** uses one drawable pixel
per guest pixel. When even 1x will not fit, the window temporarily uses Fit.
**Automatic** selects nearest sampling at exact multiples and linear sampling
when shrinking. At fractional enlargement on SDL 3.4 Metal, it uses PixelArt
within a 1920 × 1080 drawable. Other renderers and larger drawables use linear.
Screenshots use the guest's native resolution. Choose **Copy Screenshot**
in the **Display** menu to put a PNG on the host clipboard.

### Create an instance

1. Choose **New…**, then select PowerPC BeBox or AT&T Hobbit and choose
   whether to install BeOS or import a system disk.
2. Select the installation media or system disk. Blink603 mounts PowerPC
   ISO and CUE images read-only and copies imported system disks into
   the instance.
3. For PowerPC, choose **Use BeBox ROM** or **Direct Boot** and check the
   hardware settings. ROM boot uses the folder containing `bootnub.rom`
   and `bootmain.rom`. Preferences can prefill that folder. Direct Boot
   requires a readable BeOS boot kernel and compatible hardware. For DR6,
   the tested configuration uses BeBox 1.1d7 ROM with **S3 Vision864**.
4. Review the name, boot method, and files, then choose **Create Only**
   or **Create & Start**.

For a Hobbit floppy installation, select the folder containing
`installer.img` and `1of7.img` through `7of7.img`. Blink603 prepares a
hard disk and copies the floppies into the instance. Start with the
installer floppy. When it has prepared the hard disk, eject it using the
floppy control and restart. Run `/Installer` at the Hobbit shell, then
mount each numbered floppy from the instance folder as prompted.

After an installation, shut down the guest and open **Settings… → Boot**.
**Try Hard Disk** omits removable media for one launch. Choose
**Hard Disks Only** and save to make that the default for future cold
starts. Choose **Configured Drives** to use the saved installer
association again. Use **Disks** to repair IDE or SCSI drive paths,
**Media & Sharing** for floppy images, IDE optical media and shared folders,
and **Boot** to locate the ROM.

Open **Settings… → General** to change the instance name or icon. The
**Automatic** icon follows the configured processor. To select the name
field directly from the instance list, press **F2**.

In a running instance, use the machine menu to open **Instance settings**.
Hardware changes are tried at the next cold start. If initialization
fails, open the instance settings to fix the draft or use **Discard
Pending Settings** in **Boot** to return to the saved configuration.
Runtime changes can apply to the current session or be saved for the
instance. Use **Hardware** for the emulated display adapter and **Display**
for scaling and filtering. **Connections** contains NAT, TAP/UDP, port
forwarding, serial backends, and game port mappings.

Click inside the guest display to capture the mouse. Release it with
**Control + F12** on macOS or **Right Ctrl + F12** on Linux.

## Instance Library

Use **Preferences** to set the library location or the default BeBox ROM
folder. The **Library** menu in the manager’s status bar also opens the
library picker. Blink603 uses these directories by default.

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
