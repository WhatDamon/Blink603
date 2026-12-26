#!/usr/bin/env python3
"""Boot a BeOS disk image through ROM-free HLE and check the desktop."""

import argparse
import json
import statistics
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

from _integration import (TestFailure, emulator, entrypoint, guest_environment, log_tail,
                          patch_bootscript, require, run_guest, wait_for)

DURATIONS = {"cli": 25, "config": 25, "suspend": 25, "ide": 32,
             "reboot": 30, "ide-reboot": 36, "r503": 30, "r3": 38}
WIDTH, HEIGHT = 640, 480
RESTART_PROBE = b"""
if [ ! -e /boot/restart-probe-ran ]; then
    /bin/touch /boot/restart-probe-ran
    /bin/shutdown -r -q
fi
"""


def install_restart_probe(binary, work):
    run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img",
                             "beos/system/boot/Bootscript", "Bootscript"))
    script = (work / "Bootscript").read_bytes()
    end = script.find(b"\n", len(RESTART_PROBE)) + 1
    require(end and all(not line.strip() or line.startswith(b"#")
                        for line in script[:end].splitlines()),
            "Bootscript does not have room for the restart probe in its opening comments")
    patch_bootscript(work / "boot.img", script, 0, end, RESTART_PROBE)


def boot_guest(binary, work, mode):
    env = guest_environment()
    if mode in ("reboot", "ide-reboot"):
        install_restart_probe(binary, work)
        env["BEBOX_KEYS"] = "22:1c:0.15,24:1c:0.15"
    if mode == "r503":
        env["BEBOX_KEYS"] = "20:1c:0.15,24:1c:0.15,27:1c:0.15"
    if mode == "config":
        (work / "bebox.cfg").write_text(
            "scsi0 = boot.img\nheadless = yes\nnosound = yes\n"
            f"seconds = {DURATIONS[mode]}\nserial = serial\nshot = desktop.ppm\n"
        )
        args = ["-local"]
    else:
        disk = ("-scsi0", "boot.img")
        if mode in ("ide", "ide-reboot"):
            disk = ("-hd0", "mounted.img" if mode == "ide-reboot" else "boot.img")
        args = ["-noconfig", "-headless", "-nosound", *disk, "-seconds", str(DURATIONS[mode]),
                "-serial", "serial", "-shot", "desktop.ppm"]
        if mode == "r3":
            args += ["-ram", "128", "-stoponcpu1fault"]
        if mode == "cli":
            # First procedure descriptor in the stock PPC BFS module's fs_entry vector.
            args += ["-tracepc", "d8558", "-tracelimit", "1"]
        if mode == "suspend":
            args += ["-suspend", "-ram", "64", "-bbvideo", "-voodoo"]

    args.append("-stats-json")
    if mode != "ide-reboot":
        run_guest(binary, work, args, timeout=240, log="boot.log", stderr="diagnostics.log", env=env)
        return

    # A restart must keep using the already-open disk after its original path goes away.
    alias = work / "mounted.img"
    alias.symlink_to("boot.img")
    boot_log = work / "boot.log"
    diagnostics = work / "diagnostics.log"
    with emulator(binary, work, args, log=boot_log.name, stderr=diagnostics.name, env=env) as child:
        with diagnostics.open("rb") as stream:
            def mounted():
                while True:
                    offset = stream.tell()
                    line = stream.readline()
                    if not line.endswith(b"\n"):
                        stream.seek(offset)
                        return False
                    if line.startswith(b"ide: drive 0: mounted.img,"):
                        return True

            if not wait_for(child, mounted, timeout=15):
                raise TestFailure("IDE disk was not mounted before removing its path\n"
                                  + log_tail(boot_log, diagnostics))
        if child.poll() is not None:
            raise TestFailure(f"guest exited before the IDE path was removed\n"
                              f"{log_tail(boot_log, diagnostics)}")
        alias.unlink()
        try:
            status = child.wait(timeout=240)
        except subprocess.TimeoutExpired:
            raise TestFailure(f"IDE reboot timed out\n{log_tail(boot_log, diagnostics)}") from None
        if status != 0:
            raise TestFailure(f"IDE reboot exited {status}\n{log_tail(boot_log, diagnostics)}")


def read_frame(path):
    header = f"P6\n{WIDTH} {HEIGHT}\n255\n".encode()
    with path.open("rb") as shot:
        require(shot.read(len(header)) == header, f"{path.name}: expected a 640×480 RGB frame")
        size = WIDTH * HEIGHT * 3
        pixels = shot.read(size + 1)
    require(len(pixels) == size, f"{path.name}: incorrect pixel data length")
    return pixels


def check_desktop(pixels, *, tracker_open=False, r3=False):
    def colors(x0, y0, x1, y1):
        return {pixels[i:i + 3] for y in range(y0, y1)
                for i in range((y * WIDTH + x0) * 3, (y * WIDTH + x1) * 3, 3)}

    # Sample unobstructed desktop, then look for icons against that same background
    # and a contrasting panel at the top right. The dialog area should be clear.
    background = colors(500, 400, 501, 401)
    icons = colors(0, 15, 120, 75)
    deskbar = colors(520, 0, 640, 69)
    require(background < icons and len(icons - background) > 1, "desktop icons did not render")
    require(len(deskbar - background) > 1, "Deskbar did not render")
    # R4's installation volume opens a Tracker window on the left.
    clear_area = (400, 72, 478, 219) if tracker_open else (161, 72, 478, 219)
    if r3:
        # A fresh R3 installation opens its volume in Tracker through x=420.
        clear_area = (425, 72, 500, 282)
        require(len(colors(90, 52, 412, 145)) > 5, "R3 Tracker window did not render")
    require(colors(*clear_area) == background, "boot dialogs did not close after scripted Enter")


def check_boot(work, mode):
    log = (work / "boot.log").read_text(errors="replace")
    require("cpu1=running illegal=0" in log, "secondary CPU did not stay online\n" + log[-2000:])
    counters = [json.loads(line) for line in log.splitlines() if line.startswith('{"clocks":')]
    require(len(counters) == 1, "Expected a single session summary")
    stats = counters[0]
    require(min(stats["cpu0"], stats["cpu1"], stats["host_ms"]) > 0 and not stats["cpu1_faults"]
            and stats["cpu0"] + stats["cpu1"] == stats["active"] + stats["idle"], str(stats))
    if mode == "config":
        require("settings from bebox.cfg" in log, "configured launch did not load bebox.cfg")
    if mode == "cli":
        require(any(line.startswith(("cpu0 000d8558:", "cpu1 000d8558:"))
                    and line.endswith("r2=000f0000") for line in log.splitlines()),
                "kernel never entered the resident BFS fs_entry procedure")
    serial = (work / "serial").read_bytes()
    require(f"{DURATIONS[mode]:.2f} emulated s" in log and b"Kernel Debugging Land" not in serial,
            log[-3000:] + "\n" + serial[-3000:].decode(errors="replace"))
    if mode in ("ide", "ide-reboot"):
        diagnostics = (work / "diagnostics.log").read_bytes()
        require(b"ide: drive 0 cmd 20" in diagnostics, "BeOS did not read its IDE boot disk")
    if mode in ("reboot", "ide-reboot"):
        volumes = re.findall(r"^hle: booting from volume '(.+)'$", log, re.MULTILINE)
        require(log.count("hle: restart\n") == 1 and len(volumes) == 2 and volumes[0] == volumes[1],
                "guest did not reboot once from the same disk\n" + log[-4096:])
    return stats


def check_resume(binary, work, desktop):
    run_guest(binary, work, ("-noconfig", "-headless", "-nosound", "-resume", "bebox.sav",
                             "-scsi0", "boot.img", "-seconds", "0", "-shot", "loaded.ppm"),
              timeout=30, log="resume.log")
    require(read_frame(work / "loaded.ppm") == desktop,
            "loading the checkpoint changed the framebuffer")
    (work / "bebox.cfg").write_text("scsi0 = boot.img\nnosound = yes\nseconds = 3\n"
                                  "serial = continued.serial\nshot = continued.ppm\n")
    env = dict(guest_environment(), SDL_VIDEO_DRIVER="dummy", BEBOX_KEYS="0.5:1c:0.15,1.5:1c:0.15")
    run_guest(binary, work, ("-local",), timeout=25, log="continue.log", env=env)
    require(not (work / "bebox.sav").exists(), "automatic resume did not consume the checkpoint")
    continued = (work / "continue.log").read_text(errors="replace")
    io = re.search(r"bebox: io (\d+) reads / (\d+) writes", continued)
    require("state: resumed native checkpoint" in continued and "3.00 emulated s" in continued
            and io is not None and min(map(int, io.groups())) > 0
            and b"Kernel Debugging Land" not in (work / "continued.serial").read_bytes(),
            continued[-4096:])
    read_frame(work / "continued.ppm")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("image", type=Path, help="bootable BeOS PPC disk image")
    parser.add_argument("mode", choices=DURATIONS, default="cli", nargs="?")
    parser.add_argument("--repeat", type=int, default=1, help="measure independent boots from identical copies")
    args = parser.parse_args()
    if args.repeat < 1:
        parser.error("--repeat must be positive")
    if not args.image.is_file():
        print(f"skip: missing BeOS disk image: {args.image}")
        return 77
    results = [measure_boot(args.executable.resolve(), args.image, args.mode) for _ in range(args.repeat)]
    print(json.dumps({"mode": args.mode, "runs": len(results),
                      "median_host_ms": statistics.median(run["host_ms"] for run in results),
                      "median_speed_ratio": statistics.median(run["speed_ratio"] for run in results)}))


def measure_boot(binary, image, mode):
    with tempfile.TemporaryDirectory(prefix="blink-desktop-") as temp:
        work = Path(temp)
        shutil.copyfile(image, work / "boot.img")
        if mode in ("r3", "r503"):
            run_guest(binary, work, ("-noconfig", "-bfsget", "boot.img",
                                     "beos/system/kernel_joe", "kernel_joe"))
            kernel = (work / "kernel_joe").read_bytes()
            release = b"R3" if mode == "r3" else b"R5.0.3"
            require(release + b"\0" in kernel, f"Expected a BeOS {release.decode()} PowerPC kernel")
        boot_guest(binary, work, mode)
        stats = check_boot(work, mode)
        desktop = read_frame(work / "desktop.ppm")
        check_desktop(desktop, r3=mode == "r3")
        if mode == "suspend":
            check_resume(binary, work, desktop)
        return stats


if __name__ == "__main__":
    entrypoint(main)
