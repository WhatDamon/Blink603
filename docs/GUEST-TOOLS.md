# Blink603 Guest Tools

The tools CD provides the bbvideo display add-on for BeOS PowerPC. The
full local build also includes Voodoo Graphics drivers.

## Install or update

1. Boot BeOS with its working display adapter. Choose **Machine menu → Guest Tools →
   Install Guest Tools…** in the running Blink603 window. Blink603 inserts
   the installer disc. In BeOS, open the
   desktop's **Mount** menu and mount **BLINK603_TOOLS**.
2. Open **SETUP → Display** and choose **bbvideo** or **Voodoo**. Choose
   **Restore** in the bbvideo flow when a backup is available. A full
   tools disc includes Voodoo. For a disc built without Setup, use BeOS
   Terminal.

   ```sh
   sh /BLINK603_TOOLS/SCRIPTS/INSTALL.SH bbvideo
   sh /BLINK603_TOOLS/SCRIPTS/INSTALL.SH voodoo  # Full tools CD only
   ```

3. Shut down BeOS. Select **bbvideo** as the display adapter or enable the
   **Voodoo accelerator** in the instance settings, then boot again.

To update bbvideo, run `sh /BLINK603_TOOLS/SCRIPTS/INSTALL.SH bbvideo --upgrade`
and restart BeOS. Use `sh /BLINK603_TOOLS/SCRIPTS/INSTALL.SH bbvideo --rollback`
to restore the previous add-on from Terminal. The installer saves the backup
under `/boot/home/config/blink603-tools/`.

**SETUP → Display** also offers **Remove** for installed drivers. Restore
any bbvideo backup before removing a Guest Tools copy of bbvideo, then
select a working display adapter for the next boot. After removing Voodoo,
disable the Voodoo accelerator. Voodoo removal checks the installed files
against the disc and stops if any file has been replaced.

If the installer is unavailable, select **Choose Installer…** and open a
Blink603 Guest Tools disc image. Blink603 remembers it for future use.
New PowerPC instances include a CD drive. If an existing instance needs one,
shut down BeOS and choose **… → Add CD drive** in the instance manager.
Start the instance again to install Guest Tools.

Blink603 keeps the exact disc in the instance's `guest-tools/` directory
when you insert it through **Install Guest Tools**. If that copy is missing when
you resume, the instance manager can locate and restore the original ISO.

## Guest Daemon

On an installed BeOS R4.5.2 PowerPC instance, open **SETUP → Guest Daemon**
and choose **Install**. Use **Run / Startup → Running Now** to start or stop
it for the current session. **At Startup** controls whether it starts with
BeOS. After starting, Setup reports whether the daemon is running and whether
it has heard from Blink603.

Use **Update / Remove** to replace the installed files or remove the daemon
and its managed boot script entries. After updating a running daemon, stop and
start it again or restart BeOS to load the installed version.

In the instance's machine menu, open **Guest Tools → Send Text to BeOS…**
to type or paste a line of text. Wait for the confirmation, then paste in BeOS. For
automatic exchange, choose **Clipboard Sync** in the same menu. It
starts disabled and is saved per instance. Automatic exchange applies to
new clipboard text while that instance's guest window has keyboard focus.
The daemon transfers UTF-8 plain text up to 8 KiB.

The host endpoint uses serial port 2 when it has no assigned backend.
**Clipboard Unavailable** indicates that the host endpoint could
not be enabled. **Clipboard Offline** indicates that BeOS has yet to
connect. Use an instance with serial port 2 available when installing the
daemon.

## Shut down BeOS

Install or update **Guest Daemon** from the tools disc. Once the daemon is
connected, choose **Machine menu → Machine → Shut Down BeOS…** and confirm.
BeOS can ask you to save changes or cancel the shutdown. When BeOS displays
its safe-to-turn-off message, use Blink603's power button and confirm
**Power Off**. The same power button works after a shutdown started inside
BeOS.

The installer adds a notification to `UserShutdownFinishScript`. Blink603
uses it to show that a shutdown it requested is in its final stage. At this
stage, wait for BeOS to confirm that it is safe to turn off the computer.
After the daemon acknowledges the request, Blink603 allows up to ten
minutes for BeOS to close applications and for you to answer any prompts.
If BeOS reports a failure or the request times out, check the guest window.
If you cancel in BeOS, use **Machine → Stop Tracking Shutdown…** to clear
the pending progress message. A guest restart also clears it.

## Disc layout

`SETUP`, `DIAGNOSE`, and `README.TXT` are at the root of the disc. The
two applications are included when built for the disc. `SCRIPTS/` contains
the Terminal installer, `DRIVERS/` contains the included driver payloads
grouped by adapter, `SERVICES/` contains the optional guest daemon,
and `SOURCE/` contains source and build files grouped
by component.

## Display modes and compatibility

Choose a preset in **Preferences → Screen**. bbvideo offers six resolutions
from 640×480 to 1600×1200 at 60 Hz. The add-on supports preset sizes only.

- **R3, R4, R4.5.2, and R5.0.3 Professional** passed all 24 combinations of
  resolution and 8-, 15-, 16-, and 32-bit color. R3 and R4 used BeBox firmware.
- **Preview Release 2** passed all six resolutions at 8 and 32 bits.
  The updated add-on uses 32-bit color at the same resolution when an
  application requests 15- or 16-bit color.
- **Voodoo** loaded on R4.5.2 and R5.0.3 Professional, but captured frames
  were black. Guest Tools support on **DR6 and DR8** remains unverified.

## Diagnose the guest

Double-click **DIAGNOSE** on the mounted tools disc. The report shows the
BeOS release, current display dimensions and color depth, the presence of
the bbvideo and Voodoo driver files, and whether the `BEBOXSHARE` FAT volume
is mounted. Driver entries report file presence. The display mode is read
from the running desktop. To print the same report in Terminal, run
`/BLINK603_TOOLS/DIAGNOSE --print`.

## Build the CD

Download `bebox-tools.iso` from the **For BeOS** section of the
[upstream BeBox emulator download page](https://www.bebox-emu.fr/en/download.html).
Install Python 3, `bsdtar`, and `patch`, plus `hdiutil` on macOS or
`xorriso` on Linux. Use an unused output path.

```sh
python3 tools/guest/build_cd.py bebox-tools.iso Blink603-Guest-Tools.iso
```

For guests without the PowerPC development tools, build the updated add-on
in BeOS R4.5.2 and pass it to the builder with `--bbvideo-binary bbvideo.bin`.
Use `--bbvideo-only` to build a disc containing the bbvideo source and
installer. Combine it with `--bbvideo-binary` for installation in a guest
without development tools. Pass an ISO and its notices to the release
packaging options in the [build guide](BUILD.md#include-a-guest-tools-iso-in-a-release-package)
when the included components are approved for distribution.

To include the graphical installer, copy `SOURCE/SETUP/SETUP.CPP` and
`SOURCE/SETUP/SETUP.MAK` to a writable directory in BeOS R4.5.2. Rename
them to `setup.cpp` and `Makefile`, then run `make` with the PowerPC
development tools. Pass `obj.ppc/Setup` to the builder with `--setup-binary`.
Use the current Setup source, which locates the installer in `SCRIPTS/`.

To build Diagnostics the same way, copy `SOURCE/DIAGNOSE/DIAGNOSE.CPP` and
`SOURCE/DIAGNOSE/DIAGNOSE.MAK` to a writable directory as `diagnostics.cpp`
and `Makefile`. Pass `obj.ppc/Diagnostics` to the builder with
`--diagnostics-binary`.

To include Guest Daemon, copy the files from `SOURCE/BRIDGE/` into a
writable directory in BeOS. Rename them to `bridge.cpp`, `Makefile`,
`guest_link.cpp` and `guest_link.h`, respectively for `BRIDGE.CPP`,
`BRIDGE.MAK`, `LINK.CPP` and `LINK.H`. Run `make` and pass
`obj.ppc/Bridge` to the builder with `--bridge-binary`.

Use `--cirrus cirrus4mb.sh` to include a local copy of the optional R4.5.2
Cirrus patch in `DRIVERS/CIRRUS/` for manual use. The builder preserves the
upstream archive and its original notices.

The upstream archive `DRIVERS/VOODOO/TOOLS.TGZ` contains the 3dfx Glide
license and Mesa copyright notice. Its README identifies the 2D add-on as part of the upstream BeBox
emulator. Check the applicable terms for each included component before
redistributing a generated ISO.
