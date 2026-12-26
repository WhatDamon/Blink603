# Use Blink603 Guest Tools

For DR8, use the [native DR8 build](#beos-dr8). For later releases, in the running PowerPC instance, choose **Machine menu → Guest Tools →
Install Guest Tools…**. In BeOS, mount **BLINK603_TOOLS** from the desktop's
**Mount** menu and open **SETUP**.

- Choose the available disc or use **Choose ISO…**. To replace an inserted
  Guest Tools disc, unmount it in BeOS, then use **Change Disc…**.
  [Build the ISO](BUILD.md#build-the-guest-tools-iso)
- If the instance has no CD drive, shut it down and choose **… → Add CD
  drive** in the instance manager.
- If a suspended instance asks for its Guest Tools disc, select the original
  ISO. The instance manager uses it to restore the saved media.

## BeOS DR8

Start with a shut-down, installed DR8 disk that includes the stock
Metrowerks tools, headers and Cirrus and S3 example projects. Supply a
BeBox ROM directory and a new instance folder. From the repository root:

```sh
python3 tools/guest/dr8/build.py build/blink603 /path/to/beos.img /path/to/roms /path/to/DR8
build/blink603 -instance /path/to/DR8
```

The builder works on a copy. It temporarily stages sources in the two
example files and adds build commands to the startup script. DR8 itself
compiles both binaries and installs the graphics add-on ahead of Cirrus.
The builder restores the original script and examples, checks the Cirrus
driver, and publishes a separate instance. Keep the original disk for
rollback. The output contains a copy of your operating system and is for
local use.

Select **bbvideo** in Hardware for the new instance. The add-on uses
the PCI memory window DR8 gives the boot display. If bbvideo is disabled,
the original Cirrus driver remains available. Use **Preferences → Screen**
in DR8 to change modes. The driver offers indexed 8-bit and 32-bit color.
With `-v`, the host log shows scanout dimensions and drawing command counts.

BBBridge starts through `/boot/system/UserBootscript`. Keep serial port 2
free. Use **Guest Tools → Send Text to BeOS…** or enable **Clipboard Sync**
for two-way UTF-8 text. BBBridge does not implement shutdown or the later
Guest Tools installer. To disable it, remove the BBBridge launch line from
UserBootscript and restart.

To list or extract files from a shut-down DR6 or DR8 raw disk or a matching
installation ISO, use the read-only disk tools:

```sh
build/blink603 -noconfig -bfsls /path/to/beos.img /system
build/blink603 -noconfig -bfsget /path/to/beos.img /system/Bootscript Bootscript.txt
```

To import a small file, shut down DR8 and create a new disk from the
existing one. This command runs DR8’s own `dd` and verifies the file by
extracting it again. It leaves the source untouched. Choose the new disk
in the instance's disk settings to use it. The file appears at the root
of the boot volume.

```sh
python3 tools/guest/dr8/copy_in.py build/blink603 /path/to/beos.img /path/to/roms Notes.txt /path/to/new.img
```

Use a new filename of up to 31 ASCII characters, starting with a letter or
digit and containing only letters, digits, dots, underscores and hyphens.
The transfer requires a nonempty file that fits the stock S3 example source
slot (105,591 bytes on the tested DR8 installation). File attributes and
resource forks are not transferred. DR6 only supports listing and extraction.

## Display drivers

**Before upgrading Blink603**, resume any Voodoo-enabled instance saved
with checkpoint format 30 in the build that saved it. Save your work and
shut down BeOS normally. Voodoo instances now require checkpoint format 31
to restore the accelerator's display and timing state.

Open **SETUP → Display** and choose **bbvideo** or **Voodoo**. After
installation, shut down BeOS and select **bbvideo** as the display adapter or
enable the **Voodoo accelerator** before booting. Choose a bbvideo preset
in **Preferences → Screen**. [Driver compatibility](COMPATIBILITY.md#guest-tools)

For full-screen 3D, use a full Guest Tools disc and keep your desktop
adapter enabled. Select **1 TMU** or **2 TMUs** under **Voodoo accelerator**.
After restarting BeOS, open **DIAGNOSE** and check that the Voodoo driver,
`/dev/3dfx_0`, and the Glide library are present.

Guest Tools 1.2.0 selects the experimental R3 driver on BeOS R3 and the
upstream driver on R4, R4.5.2 and R5.0.3. R3 needs BeBox firmware and a
full disc with the R3 binary or the Metrowerks tools in the guest.
If an earlier Guest Tools disc installed the standard driver on R3,
use **Remove** on the new disc before installing the R3 driver.

For an installed Voodoo driver, choose **Update → Install** to install
from the disc or **Update → Restore** to return to the previous installation.
Updating keeps one backup. Removing Voodoo also deletes that backup.
Restart BeOS after a change.

Glide programs use the accelerator directly. To run a compatible BeOS
OpenGL application with the Mesa driver, type `voodoo /path/to/application`
in Terminal. If a program crashes and the display stays black, run
`glidereset` in Terminal to switch back to the desktop.

Use **Update** or **Restore** for bbvideo. Restore any available backup
before removing the Guest Tools copy. After **Remove**, select a working
display adapter for bbvideo or disable Voodoo before the next boot. Voodoo
removal stops if an installed file has been replaced. Older Voodoo
installations may need the full Guest Tools disc for file verification.

## Guest Daemon

On R3 and R4.0, the Guest Daemon binary cannot start. Setup offers removal
if an earlier disc installed it. Display drivers work independently.

In **SETUP → Guest Daemon**, choose **Install**, then **Run / Startup →
Running Now → Start Now**. **At Startup** controls future launches
independently. After **Update**, stop and start the daemon or restart BeOS
to load the installed version. **Remove** also removes its boot script entries.

The daemon needs serial port 2 with no host backend assigned. Open
**Guest Tools → Guest Daemon Status…** to check the port and running version.

- **Send Text to BeOS…** copies UTF-8 plain text up to 8 KiB to the guest
  clipboard. Paste it in BeOS after the delivery confirmation.
- **Clipboard Sync** exchanges new plain text automatically while the guest
  window has keyboard focus. It starts disabled and is saved per instance.
- **Machine → Shut Down BeOS…** requests a normal shutdown. Respond to
  any guest prompts. When BeOS says it is safe to turn off the computer,
  confirm **Power Off** in Blink603. If you cancel in BeOS, use **Machine →
  Stop Tracking Shutdown…** to clear the pending status.

## Diagnose the guest

Open **DIAGNOSE** on the disc to see the BeOS release, active display mode,
driver files, Voodoo device, Glide library, and whether **BEBOXSHARE** is
mounted. After removing Voodoo, BeOS can keep the device listed until
shutdown. For Terminal commands, open `README.TXT` on the disc.
