#!/usr/bin/env python3
"""Check Glide rendering, desktop recovery and Mesa resume on BeOS PowerPC."""

import shutil
import sys
import tempfile
from pathlib import Path

from _integration import entrypoint, guest_environment, patch_bootscript, require, run_guest
from desktop_boot_test import check_desktop, read_frame


MOUNT = b"""exec >/boot/var/tmp/vgfx.log 2>&1
set -ex
/bin/mountvolume -r -p
/bin/mountvolume BLINK603_TOOLS
cd /BLINK603_TOOLS
"""
INSTALL = b"""\
# Free space on the disposable guest disk if it includes the BeIDE documentation.
rm -rf /boot/develop/BeIDE/Documentation /boot/develop/BeIDE/optional
sh SCRIPTS/INSTALL.SH voodoo
"""
STARTUP = MOUNT + INSTALL + b"""cd /boot/var/tmp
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
RECOVERY = MOUNT + b"""if [ ! -e /boot/home/ready3d ]; then
""" + INSTALL + b"""touch /boot/home/ready3d
sync
/bin/shutdown -r -q
exit
fi
test -e /dev/3dfx_0
cd /boot/var/tmp
p=bebox-tools/3dfx-beos-ppc-1.0/tests/voodoo1
mkdir -p "$p"
gunzip -c /BLINK603_TOOLS/DRIVERS/VOODOO/TOOLS.TGZ | tar xf - "$p/test00" "$p/test11"
cd "$p"
./test00 -n 12
./test11 -n 6
./test00 -n 10000 &
pid=$!
sleep 6
kill -9 "$pid"
/boot/home/config/bin/glidereset
echo RECOVERED
sync
"""
TEAPOT = MOUNT + INSTALL + b"""cd /boot/var/tmp
p=bebox-tools/3dfx-beos-ppc-1.0/opengl/demos
mkdir -p "$p"
# R4 tar extracts only the directory entry when given a trailing slash.
gunzip -c /BLINK603_TOOLS/DRIVERS/VOODOO/TOOLS.TGZ | tar xf - "$p/teapot" "$p/bw.rgb" "$p/tile.rgb"
cd "$p"
test -e /dev/3dfx_0
sync
./teapot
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

    # Check the Miro decal after Glide's 1.7 gamma correction.
    # Average over small patches to tolerate RGB565 dithering and filtering.
    def matches(x, y, target):
        offsets = [3 * (row * 640 + col)
                   for row in range(y - 3, y + 4) for col in range(x - 3, x + 4)]
        return all(abs(sum(pixels[i + channel] for i in offsets) / len(offsets) - value) <= 32
                   for channel, value in enumerate(target))

    return (matches(270, 140, (210, 0, 3)) and matches(320, 285, (249, 204, 6))
            and matches(320, 240, (42, 128, 126)) and matches(150, 240, (215, 231, 227))
            and matches(95, 240, (0, 0, 0)) and matches(550, 240, (0, 0, 0)))


def check_teapot_resume(binary, work, args, env):
    run_guest(binary, work, (*args, "-seconds", "50", "-suspend", "-shot", "before.ppm"),
              timeout=210, env=env)
    resume = (*args, "-resume", "bebox.sav")
    run_guest(binary, work, (*resume, "-seconds", "0", "-shot", "loaded.ppm"),
              log="load.log", timeout=30, env=env)
    before = read_frame(work / "before.ppm")
    require(read_frame(work / "loaded.ppm") == before, "Mesa scanout changed on resume")
    run_guest(binary, work, (*resume, "-seconds", "3", "-shot", "continued.ppm"),
              log="continue.log", timeout=60, env=dict(env, BEBOX_SHOT_VOODOO_FLIP="1-6"))
    # The demo overlays red help text and a frame counter. Look for motion
    # in the middle of the scene so a changing counter alone cannot pass.
    frames = [read_frame(work / f"continued.ppm.{i}") for i in range(1, 7)]
    for frame in [before, *frames]:
        red = sum(r > 150 and g < 40 and b < 40
                  for r, g, b in zip(frame[::3], frame[1::3], frame[2::3]))
        require(red > 1000, "Missing Mesa teapot overlay")
    changed = sum(abs(frames[0][i] - frames[-1][i]) > 5 for y in range(150, 340)
                  for i in range((640 * y + 250) * 3, (640 * y + 420) * 3))
    require(changed > 300, "Mesa scene stopped animating after resume")


def main():
    binary, image, iso = (Path(path).resolve() for path in sys.argv[1:4])
    sample, accelerator = sys.argv[4:6]
    require(sample in ("test00", "test17", "recovery", "teapot"), "Unknown Voodoo sample")
    with tempfile.TemporaryDirectory(prefix="blink-voodoo-") as temp:
        work = Path(temp)
        shutil.copyfile(image, work / "boot.img")
        release = sys.argv[6] if len(sys.argv) > 6 else None
        if release:
            run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img",
                                     "beos/system/kernel_joe", "kernel"))
            require(release.encode("ascii") + b"\0" in (work / "kernel").read_bytes(),
                    f"Expected a BeOS {release} PowerPC disk")
        run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img",
                                 "beos/system/boot/Bootscript", "Bootscript"))
        script = (work / "Bootscript").read_bytes()
        deskbar = script.find(b"launch beos/system/Deskbar")
        start = script.find(b'if [ "$SAFEMODE" != "yes" ]', max(0, deskbar))
        require(deskbar >= 0 and start >= 0, "Guest Bootscript lacks the expected Deskbar startup")
        startup = {"recovery": RECOVERY, "teapot": TEAPOT}.get(sample, STARTUP)
        patch_bootscript(work / "boot.img", script, start, len(script),
                         startup.replace(b"SAMPLE", sample.encode("ascii")))
        env = guest_environment()
        env.pop("BEBOX_SHOT_VOODOO_FLIP", None)
        args = ("-noconfig", "-headless", "-nosound", "-ram", "128",
                accelerator, "-scsi0", "boot.img", "-scsi3", str(iso))
        if sample == "teapot":
            return check_teapot_resume(binary, work, args, env)
        if sample == "recovery":
            run_guest(binary, work, (*args, "-seconds", "105", "-shot", "desktop.ppm",
                                     "-serial", "serial"), timeout=350, env=env)
            log = (work / "run.log").read_text(errors="replace")
            require(log.count("hle: restart\n") == 1, "Expected one reboot after driver installation")
            require(b"Kernel Debugging Land" not in (work / "serial").read_bytes(), "Guest panic")
            check_desktop(read_frame(work / "desktop.ppm"), tracker_open=release == "R4")
        else:
            env.update(BEBOX_KEYS="20:1c:0.15,22:1c:0.15,26:1c:0.15,30:1c:0.15",
                       BEBOX_SHOT_VOODOO_FLIP="75-80")
            run_guest(binary, work, (*args, "-seconds", "60", "-shot", "frame.ppm"),
                      timeout=210, env=env)
        run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img", "/var/tmp/vgfx.log", "guest.log"),
                  log="extract.log")
        guest_log = (work / "guest.log").read_text(errors="replace")
        if sample == "recovery":
            require("RECOVERED" in guest_log.splitlines(), guest_log[-4096:])
            return
        require("VOODOO_DEMO_COMPLETED" in guest_log.splitlines(), guest_log[-4096:])
        # Glide swaps through black buffers during initialization.
        for flip in range(75, 81):
            frame = work / f"frame.ppm.{flip}"
            require(check_frame(frame, sample), f"{sample}: unexpected pixels at flip {flip}")


if __name__ == "__main__":
    entrypoint(main)
