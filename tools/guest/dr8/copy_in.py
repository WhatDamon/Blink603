#!/usr/bin/env python3
"""Copy one small host file into the root of a new DR8 disk using the guest's own dd."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

from build import BOOT, MARKER, VIDEO, copy_disk, extract, require, restore, run, stage


def copy_in(binary, source, rom, host, output):
    name = host.name
    require(re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,30}", name), "Use a short ASCII filename.")
    require(not output.exists() and not output.is_symlink(), "Output already exists.")
    with tempfile.TemporaryDirectory(dir=output.parent, prefix=".dr8-copy-") as temp:
        work = Path(temp)
        disk = work / "beos.img"
        copy_disk(source, disk)
        original = {path: extract(binary, work, path) for path in (BOOT, VIDEO)}
        require(MARKER in original[BOOT], "Unrecognized DR8 Bootscript.")
        limit = len(original[VIDEO])
        require(host.is_file() and 0 < host.stat().st_size <= limit, f"Expected 1 to {limit} bytes.")
        data = host.read_bytes()
        script = (f'cd /boot || exit 1\n'
                  f'if [ ! -f "{name}" ] && [ ! -d "{name}" ]; then\n'
                  f'    dd if=/boot/{VIDEO} of="{name}" bs={len(data)} count=1\nfi\n')
        listing = run(binary, work, "-bfsls", disk.name, "/")
        require(not any(line.lower().endswith("  " + name.lower()) for line in listing.splitlines()),
                "Guest destination already exists.")
        saved = stage(disk, original, {BOOT: original[BOOT].split(MARKER)[0] + script.encode(), VIDEO: data})
        run(binary, work, "-headless", "-nosound", "-ram", "32", "-rom", rom,
            "-scsi0", disk.name, "-seconds", "40", "-stoponcpu1fault", timeout=320)
        restore(disk, saved)
        for path, expected in list(original.items()) + [(name, data)]:
            require(extract(binary, work, path) == expected, f"Verification failed for {path}")
        os.link(disk, output)
    print(f"Copied {host} to /boot/{name} on {output}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("emulator", "disk", "rom", "file", "output"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    try:
        copy_in(args.emulator.resolve(), args.disk.resolve(), args.rom.resolve(),
                args.file, args.output.absolute())
    except (OSError, ValueError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"DR8 copy failed: {error}\n")


if __name__ == "__main__":
    main()
