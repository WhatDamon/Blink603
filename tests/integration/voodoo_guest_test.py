#!/usr/bin/env python3
"""Check rendered pixels from the BeOS PowerPC Glide samples."""

import shutil
import sys
import tempfile
from pathlib import Path

from _integration import entrypoint, guest_environment, patch_bootscript, require, run_guest


STARTUP = b"""exec >/boot/var/tmp/vgfx.log 2>&1
set -ex
/bin/mountvolume -r -p
/bin/mountvolume BLINK603_TOOLS
cd /BLINK603_TOOLS
# Free space on the disposable guest disk if it includes the BeIDE documentation.
rm -rf /boot/develop/BeIDE/Documentation /boot/develop/BeIDE/optional
sh SCRIPTS/INSTALL.SH voodoo
cd /boot/var/tmp
p=bebox-tools/3dfx-beos-ppc-1.0/tests/voodoo1
mkdir -p "$p"
gunzip -c /BLINK603_TOOLS/DRIVERS/VOODOO/TOOLS.TGZ | tar xf - "$p/SAMPLE" "$p/miro.3df"
sync
test -e /dev/3dfx_0
cd "$p"
./SAMPLE -n 60
echo VOODOO_DEMO_COMPLETED
sync
"""
HEADER = b"P6\n640 480\n255\n"


def check_frame(path, sample):
    frame = path.read_bytes()
    require(frame.startswith(HEADER) and len(frame) == len(HEADER) + 640 * 480 * 3,
            f"{path.name}: expected a 640x480 RGB frame")
    pixels = frame[len(HEADER):]
    if sample == "test00":
        return sum(pixel == (0, 0, 255) for pixel in
                   zip(pixels[::3], pixels[1::3], pixels[2::3])) > 300_000

    # Check distinct regions of the Miro decal and its black surround.
    # Average over small patches to tolerate RGB565 dithering and filtering.
    def matches(x, y, target):
        offsets = [3 * (row * 640 + col)
                   for row in range(y - 3, y + 4) for col in range(x - 3, x + 4)]
        return all(abs(sum(pixels[i + channel] for i in offsets) / len(offsets) - value) <= 32
                   for channel, value in enumerate(target))

    return (matches(270, 140, (184, 0, 0)) and matches(320, 285, (240, 170, 5))
            and matches(320, 240, (12, 80, 77)) and matches(150, 240, (185, 210, 200))
            and matches(95, 240, (0, 0, 0)) and matches(550, 240, (0, 0, 0)))


def main():
    binary, image, iso = (Path(path).resolve() for path in sys.argv[1:4])
    sample, accelerator = sys.argv[4:6]
    with tempfile.TemporaryDirectory(prefix="blink-voodoo-") as temp:
        work = Path(temp)
        shutil.copyfile(image, work / "boot.img")
        run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img",
                                 "beos/system/boot/Bootscript", "Bootscript"))
        script = (work / "Bootscript").read_bytes()
        deskbar = script.find(b"launch beos/system/Deskbar")
        start = script.find(b'if [ "$SAFEMODE" != "yes" ]', max(0, deskbar))
        require(deskbar >= 0 and start >= 0, "Guest Bootscript lacks the expected Deskbar startup")
        patch_bootscript(work / "boot.img", script, start, len(script),
                         STARTUP.replace(b"SAMPLE", sample.encode("ascii")))
        env = dict(guest_environment(),
                   BEBOX_KEYS="20:1c:0.15,22:1c:0.15,26:1c:0.15,30:1c:0.15",
                   BEBOX_SHOT_VOODOO_FLIP="75-80")
        run_guest(binary, work, ("-noconfig", "-headless", "-nosound", "-ram", "128",
                                 accelerator, "-scsi0", "boot.img", "-scsi3", str(iso),
                                 "-seconds", "60", "-shot", "frame.ppm"), timeout=210, env=env)
        run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img", "/var/tmp/vgfx.log", "guest.log"),
                  log="extract.log")
        guest_log = (work / "guest.log").read_text(errors="replace")
        require("VOODOO_DEMO_COMPLETED" in guest_log.splitlines(), guest_log[-4096:])
        # Glide swaps through black buffers during initialization.
        for flip in range(75, 81):
            frame = work / f"frame.ppm.{flip}"
            require(check_frame(frame, sample), f"{sample}: unexpected pixels at flip {flip}")


if __name__ == "__main__":
    entrypoint(main)
