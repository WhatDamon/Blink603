Blink603 Guest Tools
====================

In BeOS PowerPC, mount BLINK603_TOOLS from the desktop's Mount menu.
Open SETUP > Display and choose bbvideo or Voodoo. In the bbvideo flow,
you can install, update, or restore the previous driver. Full discs
include Voodoo. If Setup was omitted, use BeOS Terminal.

    sh /BLINK603_TOOLS/SCRIPTS/INSTALL.SH bbvideo

Shut down BeOS, enable bbvideo in the Blink603 instance settings,
and boot again. To update bbvideo, run the following command
and restart BeOS. The installer keeps a copy of the previous add-on.

    sh /BLINK603_TOOLS/SCRIPTS/INSTALL.SH bbvideo --upgrade

Restore that copy from Terminal with the following command.

    sh /BLINK603_TOOLS/SCRIPTS/INSTALL.SH bbvideo --rollback

SETUP also offers Remove for installed display drivers. After removing
bbvideo, select a working display adapter before booting again. After
removing Voodoo, disable the Voodoo accelerator.

bbvideo needs the BeOS PowerPC development tools or a disc with
DRIVERS/BBVIDEO/BBVIDEO.BIN. Choose a preset in Preferences > Screen.
Preview Release 2 offers 8- and 32-bit color.

The archive DRIVERS/VOODOO/TOOLS.TGZ contains the experimental Voodoo tools
on full discs.
Voodoo tests on R4.5.2 and R5.0.3 showed black frames.

    sh /BLINK603_TOOLS/SCRIPTS/INSTALL.SH voodoo

Open DIAGNOSE on a disc built with the Diagnostics application to see the
BeOS release, current display mode, driver file status and mounted share
status. Run DIAGNOSE --print to show the same report in Terminal.

On discs with SERVICES/BRIDGE, choose Guest Daemon in SETUP.
Open Guest Tools in the Blink603 machine menu to send text to BeOS
or turn on Clipboard Sync for the current instance.
For a normal shutdown, choose Machine > Shut Down BeOS in the machine
menu. Wait for BeOS to say it is safe to turn off before using Power Off.

SOURCE contains the source and build files grouped by component.

The bbvideo source and optional Voodoo archive come from the upstream
BeBox Tools ISO.
https://www.bebox-emu.fr/en/download.html
