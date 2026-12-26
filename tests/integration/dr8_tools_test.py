"""Exercise the DR8 native toolchain, framebuffer, fallback and serial clipboard."""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

from _integration import emulator, entrypoint, log_tail, require, run_guest, wait_for

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/guest/dr8"))
import build as dr8

PROBE = b"""exec >/boot/Probe.log 2>&1
set -ex
cd /boot/tmp
mwcc -RTTI -enum int -ansi off -o probe.o -c /boot/develop/projects/s3/s3.cpp
mwld -o Probe probe.o
setfile Probe
/boot/bin/BBBridge &
./Probe
"""


def check_frame(path):
    with path.open("rb") as frame:
        require(frame.readline() == b"P6\n", "Expected an RGB screenshot")
        w, h = map(int, frame.readline().split())
        require(frame.readline() == b"255\n", "Expected 8-bit RGB components")
        pixels = frame.read()
    require(len(pixels) == w * h * 3, "Truncated screenshot")
    icon = {pixels[p:p+3] for y in range(20, 70) for p in range(y*w*3, (y*w+70)*3, 3)}
    require(len(icon) > 10, "Missing the DR8 BeBox icon")


def main():
    binary, image, rom, client = (Path(arg).resolve() for arg in sys.argv[1:])
    with tempfile.TemporaryDirectory(prefix="blink-dr8-") as directory:
        work = Path(directory)
        instance = work / "test"
        dr8.build(binary, image, rom, instance)
        env = {k: v for k, v in os.environ.items() if not k.startswith("BEBOX_")}
        env.update(BEBOX_INSTANCES_DIR=directory, BEBOX_RTC_EPOCH="1794745560", TZ="UTC")
        args = ("-noconfig", "-headless", "-nosound", "-rom", rom, "-ram", "32",
                "-scsi0", "beos.img", "-stoponcpu1fault")
        shutil.copyfile(instance / "beos.img", work / "beos.img")
        run_guest(binary, work, (*args, "-seconds", "35", "-shot", "cirrus.ppm"), env=env, timeout=260)
        check_frame(work / "cirrus.ppm")
        (work / "bebox_nvram.bin").unlink()
        shutil.copyfile(instance / "beos.img", work / "beos.img")
        original = {p: dr8.extract(binary, work, p) for p in (dr8.BOOT, dr8.VIDEO)}
        dr8.stage(work / "beos.img", original, {
            dr8.BOOT: original[dr8.BOOT].split(dr8.MARKER)[0] + PROBE,
            dr8.VIDEO: (ROOT / "tests/support/dr8_probe.cpp").read_bytes(),
        })
        log = work / "run.log"
        with emulator(binary, work, (*args, "-bbvideo", "-serial2", "pty", "-seconds", "55",
                                     "-v", "-suspend", "-shot", "dr8.ppm"), env=env) as guest:
            def port():
                return re.search(r"serial2 (?:pty:)?(/dev/\S+)", log.read_text(errors="replace"))
            require(wait_for(guest, port, 15), "Missing second serial port")
            result = subprocess.run([client, port()[1], "--clipboard-only"], timeout=235)
            require(guest.wait(timeout=240) == 0, log_tail(log))
        guest_log = dr8.extract(binary, work, "Probe.log")
        require(b"CLIPBOARD_OK" in guest_log, guest_log.decode(errors="replace"))
        require(result.returncode == 0, "Host did not receive the DR8 clipboard reply")
        text = log.read_text(errors="replace")
        require("DR8: bbvideo mapped" in text and "cpu1=running illegal=0" in text, log_tail(log))
        require(re.search(r"bbvideo: 1024x768 8 bpp, fills=[1-9]", text), log_tail(log))
        check_frame(work / "dr8.ppm")
        run_guest(binary, work, (*args, "-resume", "bebox.sav", "-seconds", "0",
                                 "-shot", "resumed.ppm"), env=env, timeout=45)
        require((work / "dr8.ppm").read_bytes() == (work / "resumed.ppm").read_bytes(),
                "Restored framebuffer differs")


if __name__ == "__main__":
    entrypoint(main)
