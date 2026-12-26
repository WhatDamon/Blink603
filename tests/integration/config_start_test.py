#!/usr/bin/env python3
"""Exercise configuration lookup and startup through the executable entry point."""

import argparse
import json
import os
import re
import socket
import subprocess
import tempfile
from pathlib import Path

from _integration import emulator, entrypoint, log_tail, require, run_guest, wait_for


def run_checks(binary, work):
    def run(*args, log="run.log", cwd=work, expect_failure=False):
        run_guest(binary, cwd, args, log=log, env=dict(os.environ, SDL_VIDEO_DRIVER="dummy"),
                  expect_failure=expect_failure)
        return (cwd / log).read_text(errors="replace")

    def check(output, *patterns, absent=None):
        for pattern in patterns:
            require(re.search(pattern, output, re.MULTILINE) is not None,
                    f"missing log pattern {pattern!r}\n{output[-4096:]}")
        if absent:
            require(re.search(absent, output, re.MULTILINE) is None,
                    f"unexpected log pattern {absent!r}\n{output[-4096:]}")

    config = work / "bebox.cfg"
    check(run("-local", log="first.log"), r"^bebox\.cfg did not exist:")
    require(config.is_file() and config.stat().st_size > 0,
            f"startup did not create bebox.cfg\n{log_tail(work / 'first.log')}")
    require(all(not line or line.startswith("#") for line in config.read_text().splitlines()),
            "generated bebox.cfg contains active settings")

    # nop followed by an illegal opcode, so interactive startup terminates.
    (work / "probe.rom").write_bytes(bytes(256) + bytes.fromhex("60000000 04000000"))
    settings = "romdump = probe.rom\nram = 64\nnosound = yes\nlog = configured.log\n"
    config.write_text(settings)
    configured_log = work / "configured.log"
    ran_one = r"^bebox: ran 1 clocks\b"
    check(run("-local", log="configured.stdout"), r"^settings from bebox\.cfg$")
    check(configured_log.read_text(), r"^bebox: welcome prompt unavailable$",
          r"^bebox: ram 64 MB", r"^pci: 0: mpc105 ", ran_one)
    require(config.read_bytes() == settings.encode(), "startup changed bebox.cfg")

    recovery = work / "recovery"
    recovery.mkdir()
    recovery_settings = b"# Preserve this configuration\nscsi0 = target.img\nscsi3 = missing.cue\n"
    (recovery / "bebox.cfg").write_bytes(recovery_settings)
    (recovery / "target.img").write_bytes(bytes(512))
    for mode in ("-local", "-headless", "-noui"):
        check(run(mode, cwd=recovery, expect_failure=True), r"^hle: cannot boot$")
    require((recovery / "bebox.cfg").read_bytes() == recovery_settings
            and (recovery / "target.img").read_bytes() == bytes(512),
            "failed recovery changed its configuration or disk image")

    run("-nosplash", "-log", "cli-nosplash.log")
    check((work / "cli-nosplash.log").read_text(), ran_one, absent="welcome prompt")
    config.write_text(settings + "nosplash = yes\n")
    run("-local")
    check(configured_log.read_text(), ran_one, absent="welcome prompt")
    config.write_text(settings)
    run("-noui", "-log", "noui.log")
    check((work / "noui.log").read_text(), absent="welcome prompt")
    run("-headless", "-seconds", "0", "-ram", "32", "-log", "override.log")
    check((work / "override.log").read_text(), r"^bebox: ram 32 MB")

    (work / "retired.cfg").write_text("lang = fr\n")
    check(run("-config", "retired.cfg", "-seconds", "0", expect_failure=True),
          r"(?i)retired\.cfg, line 1: unknown option.*lang")
    check(run("-noconfig", "-lang", "fr", expect_failure=True), r"(?i)unknown option.*-lang")
    check(run("-config", "explicit-missing.cfg", "-seconds", "0", expect_failure=True),
          r"cannot open the settings file explicit-missing\.cfg")
    require(not (work / "explicit-missing.cfg").exists(), "startup created an explicit missing config")
    isolated = work / "isolated"
    isolated.mkdir()
    run("-noconfig", "-headless", "-nosound", "-romdump", "../probe.rom", "-seconds", "0", cwd=isolated)
    require(not (isolated / "bebox.cfg").exists(), "-noconfig created bebox.cfg")

    (work / "overrides.cfg").write_text(
        "romdump = probe.rom\n603e = yes\nheadless = yes\nnosound = yes\nbbvideo = yes\n"
        "voodoo = yes\nvoodoo1tmu = yes\nnet = yes\nfast = yes\n"
    )
    overrides = ("-config", "overrides.cfg", "-seconds", "0")
    disabled = "bbvideo enabled|ne2000 enabled"
    check(run(*overrides, "-no603e", "-nobbvideo", "-novoodoo", "-nonet", "-nofast"),
          "Dual603-66", "1 TMU configuration", absent=disabled)
    check(run(*overrides, "-novoodoo1tmu", "-nonet", "-nobbvideo"),
          "2 TMU configuration", absent=disabled)
    check(run(*overrides, "-novoodoo", "-novoodoo1tmu", "-nonet", "-nobbvideo", "-bbvideo"),
          "bbvideo enabled", absent="Voodoo PCI function enabled|ne2000 enabled")
    check(run(*overrides, "-nofrobnicate", expect_failure=True), "unknown option -nofrobnicate")

    (work / "idle.rom").write_bytes(bytes(256) + bytes.fromhex("48000000"))
    (work / "timed.cfg").write_text(
        "romdump = idle.rom\nheadless = yes\nnosound = yes\nseconds = 0.02\n"
    )
    timed = ("-config", "timed.cfg")
    check(run("-local", "-stats-json", "-headless", "-seconds", "0", "-log", "local-stats.log"),
          r"settings from bebox\.cfg")
    check((work / "local-stats.log").read_text(), r'^\{"clocks":0,')
    check(run(*timed), r"1333333 clocks in 0\.02 emulated s")
    check(run(*timed, "-seconds", "0.03"), r"1999999 clocks in 0\.03 emulated s")
    stats = next(json.loads(line) for line in run(*timed, "-stats-json").splitlines() if line.startswith("{"))
    require(stats["clocks"] == stats["cpu0"] == stats["idle"] == 1333333
            and stats["cpu1"] == stats["active"] == 0 and stats["host_ms"] >= 0, str(stats))
    # One sector beyond the last addressable LBA must fail even with a ROM.
    with (work / "large.img").open("wb") as disk:
        disk.truncate((1 << 37) + 512)
    check(run(*timed, "-seconds", "0", "-hd0", "large.img", expect_failure=True), "128 GiB")
    check(run(*timed, "-seconds", "nan", expect_failure=True), "invalid duration for -seconds")
    for option, value in (("-ram", "64MB"), ("-slice", "-1"),
                          ("-cdoffset", "999999999999999999999"), ("-volume", "101"),
                          ("-sharefree", "2048")):
        check(run(*timed, option, value, expect_failure=True), rf"invalid integer for {option}")

    # A second emulator must see the writer even when its path is an alias.
    disk = work / "mounted.img"
    disk.write_bytes(bytes(512))
    symlink = work / "symlink.img"
    symlink.symlink_to(disk.name)
    hardlink = work / "hardlink.img"
    os.link(disk, hardlink)
    machine = ("-noconfig", "-headless", "-nosound", "-romdump", "idle.rom")
    owner_log = work / "disk-owner.log"
    with emulator(binary, work, (*machine, "-scsi0", disk.name), log=owner_log.name) as owner:
        require(wait_for(owner, lambda: "scsi: ID 0:" in owner_log.read_text(), timeout=5),
                "owner did not mount the disk")
        for alias in (disk, symlink, hardlink):
            check(run(*machine, "-seconds", "0", "-hd0", alias.name, expect_failure=True),
                  "already in use")
        owner.terminate()
        owner.wait(timeout=5)
    check(run(*machine, "-seconds", "0", "-hd0", hardlink.name), "ide: drive 0:")

    (work / "name").write_text("Startup test\n")

    # A hard-disk trial ejects the installation disc for one launch and
    # preserves both the source association and the selected ROM.
    (work / "installer.iso").write_bytes(bytes(2048))
    boot_settings = settings + 'scsi0 = "mounted.img"\nscsi3 = "installer.iso"\n'
    config.write_text(boot_settings)
    run("-instance-disk-start", work, "-headless", "-seconds", "0")
    check(configured_log.read_text(), r"^bebox: scsi3 = empty-cd$", r"^rom: using dump probe\.rom")
    require(config.read_text() == boot_settings, "trial start changed the saved installation disc")
    run("-instance", work, "-headless", "-seconds", "0")
    check(configured_log.read_text(), r"^bebox: scsi3 = installer\.iso$")
    config.write_text(boot_settings + "boot_disk_only = yes\n")
    run("-instance", work, "-headless", "-seconds", "0")
    check(configured_log.read_text(), r"^bebox: scsi3 = empty-cd$")
    config.write_text(settings)

    pending = work / "bebox.cfg.pending"
    pending.write_text("ram = 48\nscsi0 = missing.img\n")
    run("-instance", work, "-headless", "-seconds", "0", expect_failure=True)
    require(config.read_text() == settings and pending.is_file(),
            "failed cold start changed the working configuration or discarded the draft")
    pending.write_text("ram = 48\n")
    run("-instance", work, "-headless", "-seconds", "0")
    check(configured_log.read_text(), r"^bebox: machine ready: 48 MB RAM", r"settings: pending hardware applied")
    require("ram = 48" in config.read_text() and not pending.exists(),
            "successful cold start did not adopt the draft")
    pending.write_text("ram = 32\n")
    run("-instance", work, "-headless", "-seconds", "0")
    require("ram = 48" not in config.read_text() and "ram = 32" in config.read_text(),
            "superseded draft still present")
    config.write_text(settings)

    def startup_report(*extra, expected_exit=0, headless=True, env=None):
        mode = ("-headless", "-seconds", "0") if headless else ("-nosplash",)
        receiver, sender = socket.socketpair(type=socket.SOCK_DGRAM)
        with receiver, sender:
            receiver.settimeout(5)
            result = subprocess.run(
                [binary, "-instance", work, "-manager-notify", str(sender.fileno()),
                 "-romdump", "probe.rom", "-nosound", *mode, *extra],
                cwd=work, pass_fds=(sender.fileno(),), capture_output=True, timeout=10, env=env,
            )
            require(result.returncode == expected_exit, result.stderr.decode(errors="replace"))
            return receiver.recv(192)

    require(startup_report() == bytes(1), "successful initialization did not report ready")
    report = startup_report("-serial1", "device:missing-tty", expected_exit=1)
    require(b"serial" in report and b"backend" in report, "missing backend failure details")
    report = startup_report("-wav", "missing/fail.wav", "-romdump", "idle.rom",
                            "-seconds", "0.01", expected_exit=1)
    require(report == bytes(1), "a run that failed after startup was not marked ready")
    report = startup_report(expected_exit=1, headless=False,
                            env=dict(os.environ, SDL_VIDEO_DRIVER="blink603-test-no-driver"))
    require(b"display" in report, "an inaccessible display was reported as ready")

    nvram = work / "bebox_nvram.bin"
    launch = ("-noconfig", "-headless", "-nosound", "-romdump", "idle.rom", "-seconds", "0")
    nvram.unlink()
    run(*launch)
    defaults = nvram.read_bytes()
    nvram.write_bytes(bytes([defaults[0] ^ 255]))
    check(run(*launch), "invalid NVRAM file")
    require(nvram.read_bytes() == defaults, "short NVRAM contents were partially applied")
    nvram.unlink()
    nvram.mkdir()
    check(run(*launch, expect_failure=True), "cannot save bebox_nvram.bin")
    nvram.rmdir()

    # Emit PANIC across two UARTs, then a newline and a self branch.
    (work / "panic.rom").write_bytes(bytes(256) + bytes.fromhex(
        "3c608000 38800050 988303f8 38800041 98830388 3880004e 988303f8 "
        "38800049 98830388 38800043 988303f8 3880000a 98830388 48000000"
    ))
    check(run("-noconfig", "-headless", "-nosound", "-romdump", "panic.rom", "-seconds", "1",
              "-stoponpanic"),
          "^kernel panic seen on the serial port: PANIC$", absent=r"1\.00 emulated s")
    (work / "panic.cfg").write_text(
        "romdump = panic.rom\nheadless = yes\nnosound = yes\nstoponpanic = yes\n"
    )
    check(run("-config", "panic.cfg", "-seconds", "1", "-nostoponpanic"), r"1\.00 emulated s")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="blink-config-") as temp:
        run_checks(args.executable.resolve(), Path(temp))


if __name__ == "__main__":
    entrypoint(main)
