# Acknowledgements and References

Thank you to the authors and maintainers whose work informed Blink603 or helped build it.

## Emulators and Interface Design

- **BeBox for Windows**, credited to `David Raingeard et Claude AI`, served as a behavioral reference for the early PowerPC port. We used it to compare BeOS boot sequences, device behavior, and diagnostic output, and took cues from its SDL interface. Its BeBox Tools CD is the main source for Blink603 Guest Tools. Blink603 adapts the CD's bbvideo add-on, which also served as a reference for bbvideo registers and drawing commands. The full Guest Tools build includes the Voodoo Graphics drivers from the same CD. [Upstream BeBox Tools download](https://www.bebox-emu.fr/en/download.html) · [Blink603 Guest Tools](GUEST-TOOLS.md)
- **John Rash and the BeBox emulator authors** provided the Hobbit prototype backend and its device implementations. Blink603 includes the source needed for that backend and draws on the upstream S3 Vision864 and VGA implementations for its own S3 support. The project also informed how Blink603 depicts the two rows of CPU activity LEDs on the BeBox front panel. [Upstream BeBox](https://github.com/johnrash/bebox) · [Hobbit source provenance](../src/hobbit/README.md) · [MIT license](../src/hobbit/vendor/LICENSE) · [S3 copyright notice](../src/core/s3.c)
- **MAME’s BeBox driver**, by R. Belmont and Nathan Woods, provided a reference for the PowerPC BeBox architecture and peripheral layout. [MAME BeBox driver](https://github.com/mamedev/mame/blob/master/src/mame/be/bebox.cpp)
- **86Box’s VM Manager** informed the layout of Blink603’s instance list and frequently used controls. [86Box VM Manager](https://86box.readthedocs.io/en/latest/usage/manager.html)
- **Be, Inc.** created the BeBox hardware that Blink603 emulates and the BeOS releases used to test compatibility. Be’s visual identity inspired the interface’s blue and red accents.

## Technical References

- **NXP’s PowerPC 603e manuals** document the processor version register used to identify the emulated CPU. The **Motorola MPC106 user’s manual** describes interrupt acknowledgement on the related memory controller. [MPC603e user’s manual](https://www.nxp.com/docs/en/reference-manual/MPC603EUM.pdf) · [MPC603e hardware specifications](https://www.nxp.com/docs/en/data-sheet/MPC603EEC.pdf) · [MPC106 user’s manual](https://www.nxp.com/docs/en/reference-manual/MPC106UM.pdf)

- **Cirrus Logic’s *Alpine Family Technical Reference Manual*** documents the GD5434 clock synthesizer, CRT controller timing, and guest-visible blanking and retrace status. [Cirrus Logic manual, Bitsavers mirror](https://ftpmirror.your.org/pub/misc/bitsavers/components/cirrusLogic/graphics/Alpine_VGA_Family_CL-GD543X_4X_Technical_Reference_Manual_4ed_Feb95.pdf)
- **AT&T’s *ATT92010 Programmer’s Reference Manual*** guided the implementation of Hobbit instructions, exception handling, and address translation. [AT&T manual, Bitsavers mirror](https://ftpmirror.your.org/pub/misc/bitsavers/components/att/hobbit/ATT92010_Hobbit_Programmers_Reference_Jan93.pdf)
- **Apple’s *Mac OS Runtime Architectures*** provided a reference for the PEF containers used during PowerPC BeOS boot and for unpacking pattern-initialized data. [PEF section contents](https://leopard-adc.pepas.com/documentation/mac/runtimehtml/RTArch-94.html)
- **QEMU’s QCOW2 specification** documents the disk image format that the Hobbit backend reads and writes. [QCOW2 specification](https://www.qemu.org/docs/master/interop/qcow2.html)

## Dependencies and Assets

- **SDL** provides windowing, rendering, audio, and input for the desktop interface and emulator. Builds that use `sdl2-compat` expose the SDL2 API through SDL3. [SDL](https://www.libsdl.org/) · [sdl2-compat](https://github.com/libsdl-org/sdl2-compat)
- **libslirp** provides user-mode NAT and port forwarding for guests. The Hobbit backend uses **zlib** to decompress QCOW2 data blocks. [libslirp](https://qemu.googlesource.com/libslirp/) · [zlib](https://www.zlib.net/)
- **Apple AppKit** provides the native macOS file picker and application menu. On Linux, Blink603 uses **GLib/GIO** to call the **XDG Desktop Portal** file picker over D-Bus. [AppKit](https://developer.apple.com/documentation/appkit) · [GIO](https://docs.gtk.org/gio/overview.html) · [XDG FileChooser](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.FileChooser.html)
- **Atkinson Hyperlegible** Regular and Bold, from the **Braille Institute of America** and distributed through Google Fonts, are the source for the SDL interface’s embedded glyph atlas. The fonts are available under the SIL Open Font License 1.1. [Braille Institute](https://www.brailleinstitute.org/freefont/) · [Glyph atlas details](../assets/fonts/README.md) · [Font license](../assets/fonts/Atkinson-Hyperlegible-OFL.txt)
- **CMake, CTest, Ninja, and Python** support the build and test workflows. [Build guide](BUILD.md)
