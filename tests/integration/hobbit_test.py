"""Exercise Hobbit model dispatch. Real system media are opt-in."""

import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile


def make_kernel():
    # Write a byte to RTC NVRAM, then loop forever.
    def port(number):
        return 0x00800003 + 4 * number

    code = (struct.pack(">HII", 0xC6F0, 0x38, port(0x70))
            + struct.pack(">HII", 0xC6F0, 0x5A, port(0x71))
            + struct.pack(">H", 0x0C00))
    entry = 0x08000100
    ident = b"\x7fELF\x01\x02\x01" + bytes(9)
    header = ident + struct.pack(">HHIIIIIHHHHHH", 2, 0x39D, 1, entry, 52,
                                 0, 0, 52, 32, 1, 0, 0, 0)
    segment = struct.pack(">IIIIIIII", 1, 84, entry, entry, len(code), len(code), 7, 0)
    return header + segment + code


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

    (work / "test-kernel").write_bytes(make_kernel())
    synthetic = ("-noconfig", "-hobbit", "-headless", "-hobbit-kernel", "test-kernel")
    shot_path = work / "test.ppm"
    shot_path.write_bytes(b"previous screenshot")
    shot = launch(*synthetic, "-seconds", "0", "-shot", shot_path.name)
    assert shot.returncode != 0 and "cannot save screenshot" in shot.stderr, shot
    assert shot_path.read_bytes() == b"previous screenshot"

    failed_path = work / "directory.ppm"
    failed_path.mkdir()
    shot = launch(*synthetic, "-seconds", "1", "-shot", failed_path.name)
    assert shot.returncode != 0 and "cannot save screenshot" in shot.stderr, shot
    assert failed_path.is_dir()
    assert (work / "hobbit_nvram.bin").read_bytes()[0x38] == 0x5A
    assert not list(work.glob(".blink603-export.*"))

    shot = launch(*synthetic, "-seconds", "1", "-shot", shot_path.name)
    assert shot.returncode == 0 and shot_path.read_bytes().startswith(b"P6\n"), shot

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
