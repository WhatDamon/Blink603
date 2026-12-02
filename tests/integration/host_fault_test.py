#!/usr/bin/env python3
"""Exercise opt-in fault records and system signal termination."""
import os
from pathlib import Path
import resource
import signal
import struct
import subprocess
import sys
import tempfile


def run(argv, work, env):
    return subprocess.run(argv, cwd=work, env=env, capture_output=True, timeout=10)


def check_record(path, signum, origin, synchronous):
    magic, number, thread, code, address = struct.unpack("<8sBc2xiQ", path.read_bytes())
    assert magic == b"BBOXFLT1" and number == signum and thread == origin
    if synchronous:
        assert code > 0 and address
    else:
        assert address == 0


def main():
    binary = Path(sys.argv[1]).resolve()
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    resource.setrlimit(resource.RLIMIT_FSIZE, (4096, 4096))
    env = dict(os.environ)
    env.pop("BEBOX_HOST_FAULT_LOG", None)
    with tempfile.TemporaryDirectory(prefix="bebox-host-fault-") as work:
        empty = Path(work) / "clean.record"
        plain = run([binary, "-h"], work, env)
        assert plain.returncode == 0 and not list(Path(work).iterdir())
        env["BEBOX_HOST_FAULT_LOG"] = str(empty)
        enabled = run([binary, "-h"], work, env)
        assert enabled.returncode == 0 and empty.is_file() and empty.read_bytes() == b""
        closed_stdout = Path(work) / "closed-stdout.record"
        env["BEBOX_HOST_FAULT_LOG"] = str(closed_stdout)
        quiet = run(["sh", "-c", 'exec "$1" -h 1>&-', "sh", binary], work, env)
        assert quiet.returncode == 0 and closed_stdout.read_bytes() == b""
        env["BEBOX_HOST_FAULT_LOG"] = str(empty)
        empty.write_bytes(b"keep existing data")
        conflicting = run([binary, "-h"], work, env)
        assert conflicting.returncode == 2 and empty.read_bytes() == b"keep existing data"
        if len(sys.argv) == 3:
            probe = Path(sys.argv[2]).resolve()
            for mode, signals, origin in (("main", {signal.SIGSEGV, signal.SIGBUS}, b"M"),
                                          ("worker", {signal.SIGILL}, b"W")):
                report = Path(work) / (mode + ".record")
                crashed = run([probe, report, mode], work, env)
                assert -crashed.returncode in signals, (mode, crashed.returncode, crashed.stderr)
                check_record(report, -crashed.returncode, origin, mode == "main")


if __name__ == "__main__":
    main()
