"""Compile a PowerPC clipboard client and verify the Guest Daemon over serial port 2."""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from _integration import (emulator, entrypoint, guest_environment, log_tail, patch_bootscript,
                          require, run_guest, wait_for)

SUPPORT = Path(__file__).resolve().parents[1] / "support"
START = b"""exec >/boot/var/tmp/clipboard.log 2>&1
set -ex
/bin/mountvolume -r -p -publishdos
mkdir /ProbeShare
mount -t dos /dev/disk/ide/ata/0/slave/0/0_0 /ProbeShare
cd /boot/var/tmp
"""
COMPILE = START + b"""mkdir build
cd build
cp /ProbeShare/CLIP.CPP clip.cpp
cp /ProbeShare/CLIP.MAK Makefile
make
sync
"""
EXCHANGE = START + b"""/bin/mountvolume BLINK603_TOOLS
cp /ProbeShare/PROBE.BIN Probe
chmod 755 Probe
sh /BLINK603_TOOLS/SCRIPTS/INSTALL.SH bridge --manual
sync
./Probe
echo CLIPBOARD_OK
sync
"""


def prepare(binary, work, image, script):
    shutil.copyfile(image, work / "boot.img")
    run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img", "beos/system/boot/Bootscript", "boot"))
    original = (work / "boot").read_bytes()
    deskbar = original.index(b"launch beos/system/Deskbar")
    start = original.index(b'if [ "$SAFEMODE" != "yes" ]', deskbar)
    patch_bootscript(work / "boot.img", original, start, len(original), script)


def main():
    binary, compiler, target, tools, probe = (Path(arg).resolve() for arg in sys.argv[1:6])
    with tempfile.TemporaryDirectory(prefix="blink-clipboard-") as temp:
        work = Path(temp)
        share = work / "share"
        share.mkdir()
        shutil.copyfile(SUPPORT / "clipboard_probe.cpp", share / "CLIP.CPP")
        (share / "CLIP.MAK").write_text("NAME = Probe\nTYPE = APP\nSRCS = clip.cpp\nLIBS = be\n"
                                        "include /boot/develop/etc/makefile-engine\n")
        args = ("-noconfig", "-headless", "-nosound", "-ram", "128", "-scsi0", "boot.img",
                "-share", "share", "-sharefree", "16", "-stoponcpu1fault")
        prepare(binary, work, compiler, COMPILE)
        run_guest(binary, work, (*args, "-seconds", "48"), env=guest_environment(), timeout=180)
        run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img", "/var/tmp/build/obj.ppc/Probe",
                                 "share/PROBE.BIN"))
        prepare(binary, work, target, EXCHANGE)
        run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img", "beos/system/kernel_joe", "kernel"))
        require(b"R5.0.3\0" in (work / "kernel").read_bytes(), "Expected BeOS R5.0.3 PowerPC")
        env = guest_environment()
        env.pop("BEBOX_KEYS", None)
        with emulator(binary, work, (*args, "-scsi3", tools, "-serial2", "pty", "-seconds", "95"), env=env) as guest:
            def port():
                return re.search(r"serial2 (?:pty:)?(/dev/\S+)", (work / "run.log").read_text(errors="replace"))

            require(wait_for(guest, port, 15), "No serial port\n" + log_tail(work / "run.log"))
            result = subprocess.run([probe, port()[1]], timeout=230)
            require(guest.wait(timeout=230) == 0, log_tail(work / "run.log"))
        run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img", "/var/tmp/clipboard.log", "guest.log"),
                  log="extract.log")
        require(result.returncode == 0 and "CLIPBOARD_OK" in (work / "guest.log").read_text(errors="replace"),
                log_tail(work / "guest.log", work / "run.log"))


if __name__ == "__main__":
    entrypoint(main)
