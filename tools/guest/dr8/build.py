#!/usr/bin/env python3
"""Build DR8 add-ons inside an installed BeOS copy and publish a new instance."""
import argparse
import fcntl
import mmap
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
SRC = HERE.parents[2] / "src"
BOOT = "system/Bootscript"
VIDEO = "develop/projects/s3/s3.cpp"
BRIDGE = "develop/projects/Cirrus/cirrus.cpp"
CARD = "system/add-ons/app_server/"
MARKER = b"if [ -f /fd/system/Netscript ]"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def run(binary, work, *args, timeout=20):
    env = {k: v for k, v in os.environ.items() if not k.startswith("BEBOX_")}
    env.update(BEBOX_INSTANCES_DIR=str(work), TZ="UTC", BEBOX_RTC_EPOCH="1794745560")
    result = subprocess.run([binary, "-noconfig", *args], cwd=work, env=env,
                            timeout=timeout, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log = result.stdout.decode(errors="replace")
    require(result.returncode == 0, log[-1800:])
    return log


def extract(binary, work, path):
    log = run(binary, work, "-bfsget", "beos.img", path, "extracted")
    require("Be file system version 3" in log, "Expected a raw DR8 disk.")
    return (work / "extracted").read_bytes()


def stage(disk, original, payload):
    # Only the private copy is staged. Keep file lengths and allocation unchanged.
    saved = []
    with disk.open("r+b") as file, mmap.mmap(file.fileno(), 0) as image:
        for name, content in payload.items():
            data = original[name]
            start = image.find(data)
            require(data and len(content) <= len(data) and start >= 0 and start == image.rfind(data),
                    f"Need one contiguous, unmodified {name} large enough for the build.")
            replacement = content.ljust(len(data), b" ")
            image[start:start + len(data)] = replacement
            saved.append((start, data, replacement))
    return saved


def restore(disk, saved):
    with disk.open("r+b") as file:
        for start, original, replacement in saved:
            file.seek(start)
            require(file.read(len(replacement)) == replacement, "Guest changed a staged file.")
            file.seek(start)
            file.write(original)


def copy_disk(source, disk):
    if source.name == "beos.img" and (source.parent / "bebox.cfg").is_file():
        require(not (source.parent / "bebox.sav").exists(), "Resume and shut down the source instance first.")
    with source.open("rb") as src, disk.open("xb") as dst:
        fcntl.flock(src, fcntl.LOCK_SH | fcntl.LOCK_NB)
        shutil.copyfileobj(src, dst, 1024 * 1024)


def build(binary, source, rom, output):
    require(not output.exists() and not output.is_symlink(), "Choose a new output folder.")
    require(all((rom / f).is_file() for f in ("bootnub.rom", "bootmain.rom")), "Incomplete ROM folder.")
    require(not any(c in str(rom) for c in '\r\n"') and len(os.fsencode(rom)) < 1024, "Invalid ROM path.")
    with tempfile.TemporaryDirectory(dir=output.parent, prefix=".dr8-build-") as temp:
        work = Path(temp)
        disk = work / "beos.img"
        copy_disk(source, disk)
        original = {name: extract(binary, work, name) for name in (BOOT, VIDEO, BRIDGE, CARD + "cirrus")}
        require(MARKER in original[BOOT], "Unrecognized DR8 Bootscript.")
        for directory, name in (("system", "BuildBB.log"), (CARD, "bbvideo"), ("bin", "BBBridge")):
            listing = run(binary, work, "-bfsls", disk.name, directory)
            require(not any(line.endswith("  " + name) for line in listing.splitlines()),
                    f"{name} already exists. Use a clean installation.")
        protocol = (SRC / "guest_link.h").read_bytes()
        for part in (SRC / "guest_link.c", HERE / "bridge.cpp"):
            protocol += b"\n" + part.read_bytes().replace(b'#include "guest_link.h"', b"")
        saved = stage(disk, original, {
            BOOT: original[BOOT].split(MARKER)[0] + (HERE / "install.sh").read_bytes(),
            VIDEO: (HERE / "bbvideo.cpp").read_bytes(), BRIDGE: protocol,
        })
        print("Compiling the display driver and clipboard bridge in DR8...", flush=True)
        run(binary, work, "-headless", "-nosound", "-ram", "32", "-rom", rom,
            "-scsi0", disk.name, "-seconds", "60", "-stoponcpu1fault", timeout=420)
        log = extract(binary, work, "BuildBB.log")
        require(b"DR8_BUILD_OK" in log.splitlines(), log.decode(errors="replace")[-2000:])
        restore(disk, saved)
        for name, data in original.items():
            require(extract(binary, work, name) == data, f"Original file changed: {name}")
        instance = work / "instance"
        instance.mkdir(mode=0o700)
        for path in (CARD + "bbvideo", "bin/BBBridge"):
            binary_data = extract(binary, work, path)
            require(binary_data.startswith(b"Joy!peffpwpc"), f"Missing PowerPC executable: {path}")
            (instance / Path(path).name).write_bytes(binary_data)
        require(b"/boot/bin/BBBridge" in extract(binary, work, "system/UserBootscript"),
                "Clipboard service was not installed.")
        (instance / "name").write_text("BeOS DR8 - bbvideo\n")
        (instance / "bebox.cfg").write_text(
            f'cpu = 603\nram = 32\nrom = "{rom}"\nhle = no\nscsi0 = beos.img\nbbvideo = yes\nnosplash = yes\n')
        disk.rename(instance / disk.name)
        require(not output.exists() and not output.is_symlink(), "Output already exists.")
        instance.rename(output)
    print(f"Created {output}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("emulator", type=Path)
    parser.add_argument("disk", type=Path)
    parser.add_argument("rom", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        build(args.emulator.resolve(), args.disk.resolve(), args.rom.resolve(), args.output.absolute())
    except (OSError, ValueError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"DR8 build failed: {error}\n")


if __name__ == "__main__":
    main()
