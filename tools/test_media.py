#!/usr/bin/env python3
"""Run the private guest regression suite in a disposable build directory."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OPTIONS = ("BLINK603_TEST_DISK", "BLINK603_R3_TEST_DISK", "BLINK603_R4_TEST_DISK",
           "BLINK603_R503_TEST_DISK", "BLINK603_VOODOO_TEST_ISO", "BLINK603_R3_TEST_CD",
           "BLINK603_R3_TEST_ROM", "BLINK603_DR8_TEST_DISK", "BLINK603_DR8_TEST_ROM")


def main():
    if not os.getenv("BLINK603_TEST_DISK"):
        raise SystemExit("Set BLINK603_TEST_DISK to an installed BeOS R4.5.2 disk.")
    media = {key: Path(os.environ[key]).resolve() for key in OPTIONS if os.getenv(key)}
    for key, path in media.items():
        if not (path.is_dir() if key.endswith("_ROM") else path.is_file()):
            raise SystemExit(f"Invalid media path for {key}")
    if "BLINK603_R4_TEST_DISK" in media and "BLINK603_VOODOO_TEST_ISO" not in media:
        raise SystemExit("R4 tests require BLINK603_VOODOO_TEST_ISO.")
    if ("BLINK603_DR8_TEST_DISK" in media) != ("BLINK603_DR8_TEST_ROM" in media):
        raise SystemExit("DR8 tests require both an installed disk and a ROM directory.")
    r3 = {"BLINK603_R3_TEST_CD", "BLINK603_R3_TEST_ROM"}
    if r3.intersection(media) and not (r3 | {"BLINK603_VOODOO_TEST_ISO"}).issubset(media):
        raise SystemExit("R3 Voodoo tests require the CD, ROM directory and full Guest Tools ISO.")
    with tempfile.TemporaryDirectory(prefix="blink603-media-") as tmp:
        work = Path(tmp)
        build = work / "build"
        (work / "instances").mkdir()
        env = dict(os.environ, BEBOX_INSTANCES_DIR=str(work / "instances"), TMPDIR=tmp)
        options = []
        for key, path in media.items():
            if key.endswith("_DISK"):
                disk = work / (key + ".img")
                shutil.copyfile(path, disk)
                path = disk
            options.append(f"-D{key}={path}")
        subprocess.run(["cmake", "--preset", "dev", "-B", build, *options],
                       check=True, cwd=ROOT, env=env, timeout=120)
        subprocess.run(["cmake", "--build", build, "--parallel", "4"],
                       check=True, cwd=ROOT, env=env, timeout=1200)
        subprocess.run(["ctest", "--test-dir", build, "-L", "media", "--no-tests=error",
                        "--parallel", "2", "--output-on-failure"], check=True, env=env, cwd=ROOT)


if __name__ == "__main__":
    main()
