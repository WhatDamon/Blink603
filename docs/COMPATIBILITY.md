# Tested Guest Compatibility

**✓** Verified with the listed setup · **—** No completed check recorded

## PowerPC BeBox

| BeOS | Boot setup | Installer reached | Install complete | Disk-only cold boot |
| --- | --- | :---: | :---: | --- |
| DR6 (1.1d6) | BeBox 1.1d7 ROM + S3 Vision864 | ✓ | ✓ | ✓ Browser |
| DR8 | BeBox 1.1d7 ROM | ✓ | ✓ | ✓ Desktop |
| PR2 | Built-in ROM-free boot | ✓ | ✓ | ✓ Tracker |
| R3 | BeBox boot nub + R3 CD boot main | ✓ | ✓ | ✓ Tracker and Deskbar |
| R3 | Built-in ROM-free boot | ✓ BFS initialization dialog | — | — |
| R4 | R4 ROM | ✓ | ✓ | ✓ First-run instructions |
| R4 | Built-in ROM-free boot + Cirrus VGA | ✓ | ✓ | ✓ Deskbar and first-run instructions |
| R4.5.2 | Built-in ROM-free boot | ✓ | ✓ | ✓ Tracker and Deskbar |
| R5.0.3 Professional | Built-in ROM-free boot + CUE/BIN | ✓ | ✓ | ✓ Tracker and Deskbar |

- **Media.** SCSI disk at ID 0 and installation disc at ID 3. The R4 test ISO needed 4 KiB of padding to match its declared BFS volume size.
- **R3 ROM.** Use the CD’s `beos/etc/bebox_bootmain.image` as `bootmain.rom`.
- **Additional checks.** DR6 passed mouse input and suspend/resume during installation. DR8 passed input and Terminal shutdown. Its first pointer capture under Xvfb could move the cursor to the screen edge. PR2 and R5.0.3 passed system-file comparisons against the installation media.
- **Cold boot.** Start a fresh emulator process with only the installed disk. R4.5.2 and R5.0.3 have desktop regression coverage on macOS and Linux.

## AT&T Hobbit Prototype

| Guest | Seven-disk install | Disk-only cold boot | Serial shell | Desktop |
| --- | :---: | :---: | --- | --- |
| November 1994 kernel | ✓ | ✓ | ✓ `newsh` | ✓ Browser |

**Test setup.** macOS arm64, 16 MiB RAM, 120 MiB SCSI target. With **Install
from Floppies**, the wizard prepares the target at SCSI ID 0. Boot the
installer floppy, eject it after it prepares the target, then boot from the
hard disk, run `/Installer`, and load disks 1–7.

## Reproduce the checks

| Guest | Set to an installed disk image | Run after building |
| --- | --- | --- |
| BeOS R4.5.2 | CMake cache `BLINK603_TEST_DISK` | `ctest --preset dev -L media` |
| BeOS R5.0.3 | CMake cache `BLINK603_R503_TEST_DISK` | `ctest --preset dev -R '^desktop_r503$'` |
| Hobbit | Environment `BLINK603_HOBBIT_TEST_DISK` | `ctest --preset dev -R '^hobbit$'` |

The tests boot disposable disk copies. [Build instructions](BUILD.md)
