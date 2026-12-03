Blink603 Guest Tools
====================

In BeOS PowerPC, mount BLINK603_TOOLS from the desktop's Mount menu.
Run the command for the component you want in BeOS Terminal.

    sh /BLINK603_TOOLS/INSTALL.SH bbvideo
    sh /BLINK603_TOOLS/INSTALL.SH voodoo

Shut down BeOS, enable the matching device in the Blink603 instance
settings, and boot again. To update bbvideo, run the following command
and restart BeOS. The installer keeps a copy of the previous add-on.

    sh /BLINK603_TOOLS/INSTALL.SH bbvideo --upgrade

bbvideo needs the BeOS PowerPC development tools or BBVIDEO.BIN on the
CD. Choose a preset in Preferences > Screen. Preview Release 2 offers
8- and 32-bit color. Voodoo tests on R4.5.2 and R5.0.3 showed black frames.

TOOLS.TGZ comes from the upstream BeBox Tools ISO.
https://www.bebox-emu.fr/en/download.html
