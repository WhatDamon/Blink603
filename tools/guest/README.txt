Blink603 Guest Tools
====================
BeOS PowerPC Terminal reference

From the mounted disc, change to /BLINK603_TOOLS and run:

  sh SCRIPTS/INSTALL.SH bbvideo [--status | --upgrade | --rollback | --remove]
  sh SCRIPTS/INSTALL.SH voodoo  [--status | --remove]
  sh SCRIPTS/INSTALL.SH bridge  OPTION

Choose one option per command. For bbvideo and voodoo, omit the option
to install. Bridge options are --status, --install, --start, --stop,
--enable-autostart, --disable-autostart, and --remove.

Some discs omit the Voodoo or Bridge payload. Without BBVIDEO.BIN,
the bbvideo installer builds from source using the PowerPC development tools.

If the disc includes DIAGNOSE, run ./DIAGNOSE --print. The bbvideo backup
and Guest Daemon log are in /boot/home/config/blink603-tools/.
