# Acknowledgements and References

## Emulators and interface design

- **David Raingeard et Claude AI**, BeBox for Windows and the upstream BeBox
  Tools CD. Blink603 uses it as a PowerPC behavior reference and adapts the
  bbvideo add-on. [Upstream project](https://www.bebox-emu.fr/en/download.html)
- **John Rash and the BeBox emulator authors**, Hobbit backend, VGA and
  S3 Vision864 references, and CPU activity LEDs.
  [Upstream BeBox](https://github.com/johnrash/bebox) · [Hobbit source provenance](../src/hobbit/README.md) · [S3 copyright notice](../src/core/s3.c)
- **R. Belmont and Nathan Woods**, MAME's PowerPC BeBox architecture and
  peripheral reference. [MAME BeBox driver](https://github.com/mamedev/mame/blob/master/src/mame/be/bebox.cpp)
- **86Box**, instance manager layout and controls.
  [86Box VM Manager](https://86box.readthedocs.io/en/latest/usage/manager.html)
- **Be, Inc.**, the BeBox, BeOS, and the visual identity that inspired
  Blink603's blue and red accents.

## Technical references

- **BeOS DR8** graphics, PCI, clipboard and serial interfaces. The native
  add-ons use the DR8 SDK headers, the S3 example project's hook layout
  and build settings, and the bbvideo device protocol. The SDK and example
  files come from the user's DR8 installation.

- **PowerPC 603e** processor identification and **MPC106** interrupt
  acknowledgement. [MPC603e user’s manual](https://www.nxp.com/docs/en/reference-manual/MPC603EUM.pdf) · [MPC603e hardware specifications](https://www.nxp.com/docs/en/data-sheet/MPC603EEC.pdf) · [MPC106 user’s manual](https://www.nxp.com/docs/en/reference-manual/MPC106UM.pdf)
- **ATA** cache flush command and IDENTIFY feature bits.
  [Seagate BarraCuda product manual](https://www.seagate.com/content/dam/seagate/migrated-assets/www-content/product-content/barracuda-fam/barracuda-new/en-us/docs/100817550m.pdf) · [Linux ATA definitions](https://github.com/torvalds/linux/blob/master/include/linux/ata.h)
- **Cirrus GD5434** clock synthesis, CRT timing, and retrace status.
  [Alpine Family Technical Reference Manual](https://ftpmirror.your.org/pub/misc/bitsavers/components/cirrusLogic/graphics/Alpine_VGA_Family_CL-GD543X_4X_Technical_Reference_Manual_4ed_Feb95.pdf)
- **3Dfx Voodoo Graphics** register initialization and ICS DAC video clock.
  [SST-1 specification](https://ftpmirror.your.org/pub/misc/bitsavers/components/3dfx/Voodoo1_SST-1_Spec_r1.61_199912.pdf) · [Glide SST-1 initialization](https://github.com/sezero/glide/tree/master/glide2x/sst1/init/initvg) · [MAME Voodoo reference](https://github.com/mamedev/mame/blob/master/src/devices/video/voodoo.cpp)
- **AT&T Hobbit** instructions, exceptions, and address translation.
  [ATT92010 Programmer’s Reference Manual](https://ftpmirror.your.org/pub/misc/bitsavers/components/att/hobbit/ATT92010_Programmers_Reference_Jan93.pdf)
- **PowerPC BeOS boot** PEF containers and pattern-initialized data.
  [Apple’s PEF reference](https://leopard-adc.pepas.com/documentation/mac/runtimehtml/RTArch-94.html)
- **Hobbit disk images** QCOW2 layout and storage.
  [QEMU’s QCOW2 specification](https://www.qemu.org/docs/master/interop/qcow2.html)

## Libraries and assets

- Windowing, rendering, audio, and input. [SDL3](https://www.libsdl.org/)
- User-mode NAT and compressed QCOW2 data. [libslirp](https://qemu.googlesource.com/libslirp/) · [zlib](https://www.zlib.net/)
- Native file pickers. [AppKit](https://developer.apple.com/documentation/appkit) · [GIO](https://docs.gtk.org/gio/overview.html) · [XDG FileChooser](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.FileChooser.html)
- **Braille Institute of America**, Atkinson Hyperlegible font.
  [Font project](https://www.brailleinstitute.org/freefont/) · [Glyph atlas](../assets/fonts/README.md) · [License](../assets/fonts/Atkinson-Hyperlegible-OFL.txt)
