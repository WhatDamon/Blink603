Blink603 Guest Tools
====================

In BeOS PowerPC, mount BLINK603_TOOLS from the desktop's Mount menu.
Double-click SETUP to install or update bbvideo, or restore the previous
driver. If Setup was omitted from your build, use BeOS Terminal.

    sh /BLINK603_TOOLS/INSTALL.SH bbvideo

Shut down BeOS, enable bbvideo in the Blink603 instance settings,
and boot again. To update bbvideo, run the following command
and restart BeOS. The installer keeps a copy of the previous add-on.
Use the following command to restore that copy from Terminal.

    sh /BLINK603_TOOLS/INSTALL.SH bbvideo --rollback

    sh /BLINK603_TOOLS/INSTALL.SH bbvideo --upgrade

bbvideo needs the BeOS PowerPC development tools or BBVIDEO.BIN on the
CD. Choose a preset in Preferences > Screen. Preview Release 2 offers
8- and 32-bit color.

If the CD contains TOOLS.TGZ, it also includes the experimental Voodoo tools.
Voodoo tests on R4.5.2 and R5.0.3 showed black frames.

    sh /BLINK603_TOOLS/INSTALL.SH voodoo

Open DIAGNOSE on a disc built with the Diagnostics application to see the
BeOS release, current display mode, driver file status and mounted share
status. Run DIAGNOSE --print to show the same report in Terminal.

The bbvideo sources and optional TOOLS.TGZ come from the upstream BeBox Tools ISO.
https://www.bebox-emu.fr/en/download.html
