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

Open **SETUP → Display** and choose **bbvideo** or **Voodoo**. After
installation, shut down BeOS and select **bbvideo** as the display adapter or
enable the **Voodoo accelerator** before booting. Choose a bbvideo preset
in **Preferences → Screen**. [Driver compatibility](COMPATIBILITY.md#guest-tools)

Use **Update** or **Restore** for bbvideo. Restore any available backup
before removing the Guest Tools copy. After **Remove**, select a working
display adapter for bbvideo or disable Voodoo before the next boot. Voodoo
removal stops if an installed file has been replaced. Older Voodoo
installations may need the full Guest Tools disc for file verification.

## Guest Daemon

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
driver file presence, and whether **BEBOXSHARE** is mounted. For Terminal
commands, open `README.TXT` on the disc.
