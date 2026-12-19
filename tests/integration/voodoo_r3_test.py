#!/usr/bin/env python3
"""Build the experimental driver with the R3 compiler and exercise it after reboot."""

import io
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile

from _integration import TestFailure, entrypoint, guest_environment, patch_bootscript, require, run_guest
from voodoo_guest_test import check_frame

ROOT = Path(__file__).resolve().parents[2]
STARTUP = b"""exec >/boot/home/r3.log 2>&1
set -ex
mountvolume -r -p
mountvolume R3PROBE
sh /R3PROBE/RUN.SH
sync
"""
RUN = """set -ex
cd /boot/home
dest=/boot/beos/system/add-ons/kernel/drivers/thdfx
installer=/R3PROBE/SCRIPTS/INSTALL.SH
lib=/boot/develop/lib/ppc
if [ ! -f "$dest" ]; then
    test "$(sh "$installer" voodoo --status)" = available-r3
    sh "$installer" voodoo
    cp /R3PROBE/CHECK.C check.c
    mwcc -c check.c -I- -I. -O2 -o check.o
    mwldppc -o check check.o -nodefaults "$lib/start_dyn.o" "$lib/init_term_dyn.o" "$lib/libroot.so"
    cp /R3PROBE/TEST00 test00
    cp /R3PROBE/TEST17 test17
    cp /R3PROBE/MIRO.3DF miro.3df
    chmod 755 test00 test17 check
    sync
    shutdown -r -q
    exit
fi
./check
sync
export SST_INITDEBUG=1
./test00 -n 12
./test17 -n 30
echo GLIDE_OK
sync
unset SST_INITDEBUG
./test00 -n 10000 &
pid=$!
sleep 6
kill -9 "$pid"
./config/bin/glidereset
./check
sh "$installer" voodoo --remove
test ! -e "$dest"
test ! -e config/lib/lib3DfxGlide2X.so
echo RECOVERED
sync
"""


def make_probe(work, tools):
    cd = work / "cd"
    cd.mkdir()
    for folder in ("SCRIPTS", "SOURCE/VOODOO/R3", "DRIVERS/VOODOO"):
        (cd / folder).mkdir(parents=True)
    shutil.copyfile(ROOT / "tools/guest/install.sh", cd / "SCRIPTS/INSTALL.SH")
    shutil.copyfile(ROOT / "tools/guest/r3/thdfx.c", cd / "SOURCE/VOODOO/R3/THDFX.C")
    shutil.copyfile(ROOT / "tests/support/r3_voodoo_check.c", cd / "CHECK.C")
    (cd / "RUN.SH").write_text(RUN)
    files = {"tests/voodoo1/test00": "TEST00", "tests/voodoo1/test17": "TEST17",
             "tests/voodoo1/miro.3df": "MIRO.3DF"}
    try:
        data = subprocess.check_output(["bsdtar", "-xOf", tools, "DRIVERS/VOODOO/TOOLS.TGZ"],
                                       timeout=30)
        (cd / "DRIVERS/VOODOO/TOOLS.TGZ").write_bytes(data)
        with tarfile.open(fileobj=io.BytesIO(data)) as archive:
            for name, target in files.items():
                member = archive.getmember("bebox-tools/3dfx-beos-ppc-1.0/" + name)
                require(member.isfile(), f"Expected a regular file for {name}")
                (cd / target).write_bytes(archive.extractfile(member).read())
        image = work / "probe.iso"
        if sys.platform == "darwin":
            command = ["hdiutil", "makehybrid", "-iso", "-iso-volume-name", "R3PROBE"]
        else:
            command = ["xorriso", "-as", "mkisofs", "-R", "-V", "R3PROBE"]
        subprocess.run([*command, "-o", image, cd], check=True, timeout=60)
    except (subprocess.SubprocessError, tarfile.TarError, KeyError) as error:
        raise TestFailure(f"Cannot build R3 probe CD from {tools}: {error}") from error


def prepare_disk(binary, work, cd):
    # The PPC partition on the R3 hybrid CD is measured in 512-byte sectors.
    run_guest(binary, work, ("-noconfig", "-cdextract", cd, "131424", "933800", "disk.img"))
    run_guest(binary, work, ("-noconfig", "-bfsget", "disk.img",
                             "beos/etc/bebox_bootmain.image", "bootmain.rom"))
    run_guest(binary, work, ("-noconfig", "-bfsget", "disk.img",
                             "beos/system/boot/Bootscript", "boot"))
    script = (work / "boot").read_bytes()
    deskbar = script.find(b"launch beos/system/Deskbar")
    start = script.find(b"\n", deskbar) + 1
    require(deskbar >= 0 and start > 0 and start + len(STARTUP) <= len(script),
            "Unexpected R3 Bootscript")
    patch_bootscript(work / "disk.img", script, start, len(script), STARTUP, all_copies=True)


def main():
    binary, cd, rom, tools = (Path(arg).resolve() for arg in sys.argv[1:5])
    accelerator = sys.argv[5]
    tmu = 1 if accelerator == "-voodoo1tmu" else 2
    with tempfile.TemporaryDirectory(prefix="blink-r3-") as temp:
        work = Path(temp)
        prepare_disk(binary, work, cd)
        make_probe(work, tools)
        env = guest_environment()
        env.update(BEBOX_KEYS="12:1c:0.1,20:1c:0.15,22:1c:0.15,28:1c:0.15,35:1c:0.15",
                   BEBOX_SHOT_VOODOO_FLIP="75-166")
        args = ("-noconfig", "-headless", "-nosound", "-ram", "128", accelerator,
                "-rom", rom, "-bootmain", "bootmain.rom", "-scsi0", "disk.img",
                "-scsi3", "probe.iso", "-serial", "serial", "-seconds", "215",
                "-shot", "frame.ppm")
        # A build or device failure can prevent the requested flips entirely.
        # Preserve the guest compiler diagnostics alongside the host failure.
        failure = None
        try:
            run_guest(binary, work, args, timeout=850, env=env)
        except TestFailure as error:
            failure = error
        run_guest(binary, work, ("-noconfig", "-bfsget", "disk.img", "home/r3.log", "guest.log"),
                  log="extract.log")
        log = (work / "guest.log").read_text(errors="replace")
        if failure:
            raise TestFailure(f"{failure}\n{log[-4096:]}") from failure
        require("Kernel Debugging Land" not in (work / "serial").read_text(errors="replace"),
                "R3 kernel panic")
        lines = log.splitlines()
        require(lines.count("DRIVER_OK") == 2 and "GLIDE_OK" in lines and "RECOVERED" in lines
                and log.count(f"Num TMUs:{tmu}") == 2, log[-4096:])
        # Each Glide startup swaps through 74 blank frames before the sample.
        for sample, first in (("test00", 75), ("test17", 161)):
            for flip in range(first, first + 6):
                require(check_frame(work / f"frame.ppm.{flip}", sample),
                        f"{sample}: unexpected pixels at flip {flip}")


if __name__ == "__main__":
    entrypoint(main)
