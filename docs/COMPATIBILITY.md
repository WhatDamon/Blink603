# Guest Compatibility

**✓** Verified for the listed setup · **—** Unverified

## PowerPC BeBox

| BeOS | Boot setup | Installer | Install | Disk-only boot |
| --- | --- | :---: | :---: | :---: |
| DR6 (1.1d6) | BeBox 1.1d7 ROM + S3 Vision864 | ✓ | ✓ | ✓ |
| DR8 | BeBox 1.1d7 ROM | ✓ | ✓ | ✓ |
| PR2 | Direct Boot | ✓ | ✓ | ✓ |
| R3 | BeBox boot nub + R3 CD boot main | ✓ | ✓ | ✓ |
| R3 | Direct Boot | ✓ BFS initialization | — | — |
| R4 | R4 ROM | ✓ | ✓ | ✓ |
| R4 | Direct Boot + Cirrus VGA | ✓ | ✓ | ✓ |
| R4.5.2 | Direct Boot | ✓ | ✓ | ✓ |
| R5.0.3 Professional | Direct Boot + CUE/BIN installation media | ✓ | ✓ | ✓ |

For these configurations, use a SCSI hard disk at ID 0 and installation
media at ID 3. For R3 ROM boot, copy the CD's
`beos/etc/bebox_bootmain.image` to `bootmain.rom` in the ROM folder.
If an R4 image ends before its declared BFS volume size, pad it to that size.

## AT&T Hobbit Prototype

| Guest | Install from floppies | Disk-only boot | Shell | Desktop |
| --- | :---: | :---: | :---: | :---: |
| November 1994 kernel | ✓ | ✓ | ✓ `newsh` | ✓ Browser |

The verified configuration uses 16 MiB RAM and a 120 MiB SCSI disk at ID 0.

## Guest Tools

| Component | BeOS PowerPC | Support |
| --- | --- | --- |
| bbvideo | PR2 | ✓ 8- and 32-bit color. Requests for 15- or 16-bit color use 32-bit. |
| bbvideo | R3, R4, R4.5.2, R5.0.3 Professional | ✓ 8-, 15-, 16-, and 32-bit color. R3 and R4 use BeBox firmware. |
| Guest Daemon | R4.5.2 | ✓ Clipboard and normal shutdown request |
| Voodoo Graphics | R4.5.2 | Experimental. Glide clear and textured rendering pass the media tests. |
| Voodoo Graphics | R5.0.3 Professional | Experimental. The driver loads. Black output was reported in earlier tests. |
| Guest Tools | DR6, DR8 | — |

bbvideo provides six presets from 640×480 to 1600×1200 at 60 Hz.
