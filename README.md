# Blink603

![Blink603 Instance Manager](./assets/screenshots/manager.png)

Blink603 emulates the dual-processor PowerPC BeBox 603/66 and 603e/133
and the AT&T Hobbit prototype on macOS and Linux. The instance manager
keeps each guest's hardware settings, disks, and saved state together.

## Create and start an instance

1. Open Blink603, choose **New…**, then select a machine and choose whether
   to install BeOS or import a system disk.
2. Select the media. For PowerPC, choose **Use BeBox ROM** or **Direct
   Boot**. A ROM folder contains `bootnub.rom` and `bootmain.rom`.
   [Compatible boot setups](docs/COMPATIBILITY.md)
3. Review the files and choose **Create Only** or **Create & Start**.
   Blink603 copies imported system disks into the instance.

For a Hobbit floppy installation, select the folder containing
`installer.img` and `1of7.img` through `7of7.img`. Boot the installer
floppy to prepare the hard disk, then eject it and restart. Run
`/Installer` at the Hobbit shell and insert disks 1–7 as prompted.

After installing BeOS, open **Settings… → Boot**. **Try Hard Disk** skips
removable media once. Save **Hard Disks Only** to use it for future cold
starts, or choose **Configured Drives** to boot with the saved media again.

Click the guest display to capture the mouse. Release it with
**Control + F12** on macOS or **Right Ctrl + F12** on Linux.

## Instance settings

- **General** changes the name and icon. The **Automatic** icon follows
  the processor. Press **F2** in the instance list to edit the name.
- **Hardware** selects the emulated display adapter and other devices.
  Hardware changes take effect at the next cold start. Use **Discard Pending
  Settings** in **Boot** to recover from a failed configuration.
- **Display** sets scaling and filtering. **Fit to Window** preserves the
  aspect ratio, **Integer Scale** uses the largest whole-number multiple
  that fits, and **Original Pixels (1x)** uses one drawable pixel per guest
  pixel. Blink603 uses Fit when 1x exceeds the viewport. For Fit, choose
  **Automatic**, **Nearest**, or **Linear** filtering. Use the running
  window's **Display** menu to change scaling or copy a screenshot at
  guest resolution.
- **Disks** repairs IDE or SCSI drive paths. **Media & Sharing** manages
  removable media and shared folders. **Connections** configures networking,
  serial ports, and game ports.

From a running PowerPC instance, use the machine menu to change runtime
settings or suspend the guest. Resume a suspended instance from the manager.

## Instance library

Choose a library or default BeBox ROM folder in **Preferences**. The default
library is `~/Library/Application Support/Blink603/Instances` on macOS and
`$XDG_DATA_HOME/blink603/instances` on Linux
(`~/.local/share/blink603/instances` when unset).

If the manager reports **Name unavailable**, select the instance and press
**F2** to save a new name. For **Missing settings** or **Invalid settings**,
open the instance folder and restore or repair `bebox.cfg`. The manager can
recognize an incomplete instance when `beos.img` and either the name or
configuration file remain.

Close an instance before moving its folder to another library. Update paths
to any external media and shared folders that moved.

## Documentation

- [Install and use Guest Tools](docs/GUEST-TOOLS.md)
- [Build and package Blink603](docs/BUILD.md)
- [Acknowledgements and technical references](docs/ACKNOWLEDGEMENTS.md)

Blink603 is independent of Be, Inc. Its original code uses the
[MIT License](LICENSE).
