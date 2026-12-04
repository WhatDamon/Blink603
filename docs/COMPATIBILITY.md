# Tested Guest Compatibility

These results come from BeOS guest tests on earlier Blink603 builds. Each
result applies to the media, firmware, and host configuration used in the
test. A disk-only cold boot starts a fresh emulator process with the
installed disk attached and the installation media detached.

## PowerPC BeBox

Each release below completed installation and reached the desktop on a
disk-only cold boot. The firmware and media notes describe the setups that
passed.

| BeOS release | Tested boot setup | Verified result |
| --- | --- | --- |
| Developer Release 6 (1.1d6) | BeBox 1.1d7 firmware, S3 Vision864, and a SCSI installation CD | The Installer formatted a blank SCSI disk and completed the installation. A disk-only cold boot reached the Browser desktop. Mouse input and suspend/resume worked during the install. |
| Developer Release 8 (DR8) | BeBox 1.1d7 firmware and a SCSI installation CD | On Linux, the Installer completed the copy and the installed disk cold-booted to the desktop. Mouse input opened guest applications. Keyboard input executed commands in Terminal, and the guest shut down from Terminal. |
| Preview Release 2 (PR2) | Built-in ROM-free boot and a SCSI installation CD | On Linux, the Installer formatted and populated a blank BFS disk. A disk-only cold boot reached Tracker. The installed kernel, Tracker, and Deskbar matched the CD copies. |
| Release 3 (R3) | A BeBox boot nub and the `beos/etc/bebox_bootmain.image` from the R3 CD, used as `bootmain.rom`, or built-in ROM-free boot | On Linux, the original firmware completed installation and a disk-only cold boot reached Tracker and Deskbar. A later ROM-free check reached the Installer, detected the blank SCSI target, and opened the BFS initialization dialog. |
| Release 4 (R4) | R4 firmware or built-in ROM-free boot with Cirrus VGA, and a copy of the test ISO padded by 4 KiB to match its declared BFS volume size | Installation completed with both firmware paths. With ROM-free boot, the Linux installer initialized a blank SCSI disk and copied the system. A disk-only cold boot on macOS reached Deskbar and opened the Release 4 first-run instructions. |
| Release 4.5.2 | Built-in ROM-free boot and a SCSI installation CD | Installation and disk-only startup reached Tracker and Deskbar. The installed image serves as the desktop regression baseline on macOS and Linux. |
| Release 5.0.3 Professional | Built-in ROM-free boot and a SCSI CUE/BIN installation disc | Installation, guest shutdown, and a disk-only cold boot to Tracker and Deskbar passed on Linux and native arm64 macOS. About BeOS reported R5.0.3. Four installed system files matched the CD copies. |

For the SCSI installation setups, the target disk was attached at ID 0 and the
installation disc at ID 3. The first mouse capture under Xvfb could move the
DR8 guest pointer to the edge of the screen.

## AT&T Hobbit Prototype

The Hobbit backend completed the base seven-disk installation through
Blink603’s C API on macOS arm64 with 16 MiB of guest RAM. The test booted
an existing system disk and formatted a blank 120 MiB target disk at SCSI
ID 1 from the guest. It then booted the installer floppy with the prepared
disk at ID 0, booted from that disk to launch `/Installer`, loaded disks 1
through 7, and confirmed installation. A fresh process booted only the
installed SCSI disk and reached `newsh` with the November 1994 kernel.
Running `/system/browser &` opened the Browser.

## Reproducing the Boot Checks

Set the CMake cache variable `BLINK603_TEST_DISK` to an installed BeOS
R4.5.2 PowerPC disk image when configuring the `dev` preset. Build the
preset and run `ctest --preset dev -L media`. These tests boot a disposable
copy of the supplied disk and check the desktop alongside storage and
instance workflows.

Set `BLINK603_R503_TEST_DISK` to an installed BeOS R5.0.3 Professional
PowerPC disk to add `desktop_r503`. The test boots a copy of the disk through
the built-in ROM-free path with the installation media detached. It checks
the PowerPC kernel version and verifies that Tracker and Deskbar render.

For Hobbit, set `BLINK603_HOBBIT_TEST_DISK` to a compatible system disk
image and run `ctest --preset dev -R '^hobbit$'` after building the
`dev` preset. With the disk set, the test checks for `newsh` on serial
output and a rendered guest display. [Build instructions](BUILD.md)
