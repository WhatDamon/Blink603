"""Exercise Hobbit model dispatch. Real system media are opt-in."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


binary = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="blink603-hobbit-test-") as temp:
    work = Path(temp)

    def launch(*args):
        return subprocess.run([binary, *args], cwd=work, capture_output=True,
                              text=True, errors="replace", timeout=90)

    bad_ram = launch("-noconfig", "-hobbit", "-headless", "-ram", "12", "-seconds", "0")
    assert bad_ram.returncode == 2 and "4, 8, 16, 20 or 32" in bad_ram.stderr, bad_ram
    missing = launch("-noconfig", "-hobbit", "-headless", "-seconds", "0",
                     "-scsi0", "missing.img")
    assert missing.returncode != 0 and "missing.img" in missing.stderr, missing
    snapshot = launch("-noconfig", "-hobbit", "-headless", "-suspend", "-seconds", "0")
    assert snapshot.returncode == 2 and "suspend" in snapshot.stderr, snapshot

    image = os.environ.get("BLINK603_HOBBIT_TEST_DISK")
    if image:
        shutil.copyfile(image, work / "disk.img")
        (work / "bebox.cfg").write_text("cpu = hobbit\nram = 32\nscsi0 = disk.img\n")
        boot = launch("-config", "bebox.cfg", "-headless", "-fast", "-seconds", "15",
                      "-serial", "guest.log", "-shot", "guest.ppm")
        assert boot.returncode == 0 and "dual AT&T 92010" in boot.stdout, boot
        assert b"newsh" in (work / "guest.log").read_bytes()
        frame = (work / "guest.ppm").read_bytes()
        assert frame.startswith((b"P6\n640 480\n255\n", b"P6\n800 600\n255\n"))
        assert len(set(frame[20:])) > 8
