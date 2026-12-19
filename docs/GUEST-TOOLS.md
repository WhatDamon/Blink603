# Use Blink603 Guest Tools

In the running PowerPC instance, choose **Machine menu → Guest Tools →
Install Guest Tools…**. In BeOS, mount **BLINK603_TOOLS** from the desktop's
**Mount** menu and open **SETUP**.

- Choose the available disc or use **Choose ISO…**. To replace an inserted
  Guest Tools disc, unmount it in BeOS, then use **Change Disc…**.
  [Build the ISO](BUILD.md#build-the-guest-tools-iso)
- If the instance has no CD drive, shut it down and choose **… → Add CD
  drive** in the instance manager.
- If a suspended instance asks for its Guest Tools disc, select the original
  ISO. The instance manager uses it to restore the saved media.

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
