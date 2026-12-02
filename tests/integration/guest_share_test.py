#!/usr/bin/env python3
"""Read and update the shared IDE disk through the BeOS ATA driver."""

import argparse
import shutil
import tempfile
from pathlib import Path

from _integration import (TestFailure, entrypoint, guest_environment, log_tail,
                          patch_bootscript, require, run_guest)

# This script runs inside the guest, using its native ATA and DOS filesystem tools.
SHARE_PROBE = br'''exec >/boot/var/tmp/share.log 2>&1
set -e
p=/dev/disk/ide/ata/0/slave/0/raw
dd if="$p" of=/boot/var/tmp/share.raw bs=512 skip=387 count=2
printf 'world\n' >/boot/var/tmp/share.new
dd if=/boot/var/tmp/share.new of="$p" bs=512 seek=387 count=1 conv=sync
/bin/mountvolume -r -p -publishdos
mkdir /ShareTest
mount -t dos /dev/disk/ide/ata/0/slave/0/0_0 /ShareTest
printf 'guest file\n' >/ShareTest/GUEST.TXT
mkdir /ShareTest/NewDir
mv /ShareTest/sub/b.txt /ShareTest/NewDir/renamed.txt
sync
unmount /ShareTest
sync
'''


def check_share(binary, work):
    shared = work / "shared"
    (shared / "sub").mkdir(parents=True)
    (shared / "Long file name.txt").write_bytes(b"hello\n")
    (shared / "sub/b.txt").write_bytes(b"nested\n")

    def extract(guest_path, output):
        run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img", guest_path, output),
                  log=f"extract-{output}.log")

    extract("/beos/system/boot/Bootscript", "Bootscript")
    script = (work / "Bootscript").read_bytes()
    deskbar = script.find(b"launch beos/system/Deskbar")
    require(deskbar >= 0, "Bootscript does not launch Deskbar")
    start = script.find(b'if [ "$SAFEMODE" != "yes" ]', deskbar)
    require(start >= 0, "Bootscript has no post-Deskbar probe insertion point")
    patch_bootscript(work / "boot.img", script, start, len(script), SHARE_PROBE)

    run_guest(binary, work, ("-noconfig", "-headless", "-nosound", "-scsi0", "boot.img",
                             "-share", "shared", "-sharefree", "16", "-seconds", "35"),
              timeout=225, env=guest_environment())
    try:
        extract("/var/tmp/share.raw", "share.raw")
        expected_raw = b"hello\n".ljust(512, b"\0") + b"nested\n".ljust(512, b"\0")
        require((work / "share.raw").read_bytes() == expected_raw,
                "guest did not read both host files through ATA")
        for name, expected in (("Long file name.txt", b"world\n"),
                               ("GUEST.TXT", b"guest file\n"),
                               ("NewDir/renamed.txt", b"nested\n")):
            path = shared / name
            require(path.is_file() and path.read_bytes() == expected,
                    f"guest changes did not reach the host file {name}")
        require(not (shared / "sub/b.txt").exists(), "guest rename left the old host file behind")
    except TestFailure as error:
        try:
            extract("/var/tmp/share.log", "share.log")
        except TestFailure:
            raise error from None
        raise TestFailure(f"{error}\n{log_tail(work / 'share.log')}") from None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("image", type=Path, help="bootable BeOS PPC disk image")
    args = parser.parse_args()
    if not args.image.is_file():
        print(f"skip: missing BeOS disk image: {args.image}")
        return 77
    binary = args.executable.resolve()
    with tempfile.TemporaryDirectory(prefix="blink-share-") as temp:
        work = Path(temp)
        shutil.copyfile(args.image, work / "boot.img")
        check_share(binary, work)


if __name__ == "__main__":
    entrypoint(main)
