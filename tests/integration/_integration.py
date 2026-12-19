"""Shared process and disk-image helpers for emulator integration tests."""

import mmap
import os
import subprocess
import sys
import time
from contextlib import ExitStack, contextmanager


class TestFailure(Exception):
    """An integration check failed."""


def require(condition, message):
    if not condition:
        raise TestFailure(message)


def entrypoint(main):
    try:
        sys.exit(main())
    except (TestFailure, OSError) as error:
        sys.exit(str(error))


def log_tail(*paths):
    sections = []
    for path in paths:
        with path.open("rb") as log:
            log.seek(max(0, path.stat().st_size - 4096))
            sections.append(f"{path.name}:\n{log.read(4096).decode(errors='replace').rstrip()}")
    return "\n".join(sections)


@contextmanager
def emulator(binary, work, args, *, log="run.log", stderr=None, env=None):
    """Start the emulator with file-backed logs and reap it on every exit path."""
    with ExitStack() as stack:
        out = stack.enter_context((work / log).open("wb"))
        err = stack.enter_context((work / stderr).open("wb")) if stderr else out
        child = subprocess.Popen([binary, *args], cwd=work, env=env,
                                 stdin=subprocess.DEVNULL, stdout=out, stderr=err)
        try:
            yield child
        finally:
            if child.poll() is None:
                child.kill()
                child.wait(timeout=5)


def run_guest(binary, work, args, *, timeout=25, log="run.log", stderr=None,
              env=None, expect_failure=False):
    logs = [work / log] + ([work / stderr] if stderr else [])
    with emulator(binary, work, args, log=log, stderr=stderr, env=env) as child:
        try:
            status = child.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            raise TestFailure(f"{args[0]} timed out after {timeout}s\n{log_tail(*logs)}") from None
    succeeded = status > 0 if expect_failure else status == 0
    if not succeeded:
        raise TestFailure(f"{args[0]} exited {status} unexpectedly\n{log_tail(*logs)}")


def wait_for(child, ready, timeout):
    deadline = time.monotonic() + timeout
    while not ready():
        if child.poll() is not None or time.monotonic() >= deadline:
            return False
        time.sleep(0.01)
    return True


def patch_bootscript(image, script, start, end, replacement, *, all_copies=False):
    """Patch the Bootscript in place. R3 installation media contain duplicate copies."""
    require(bool(script) and 0 <= start <= end <= len(script)
            and len(replacement) <= end - start, "Bootscript patch does not fit")
    with image.open("r+b") as image_file, mmap.mmap(image_file.fileno(), 0) as disk:
        offset = disk.find(script)
        require(offset >= 0 and (all_copies or disk.rfind(script) == offset),
                "missing or ambiguous Bootscript in the image")
        while offset >= 0:
            disk[offset + start:offset + end] = replacement.ljust(end - start, b" ")
            if not all_copies:
                break
            offset = disk.find(script, offset + len(script))


def guest_environment():
    # A stable RTC and keyboard schedule make the installed guest repeatable.
    env = dict(os.environ, TZ="UTC", BEBOX_RTC_EPOCH="1794745560",
               BEBOX_KEYS="20:1c:0.15,22:1c:0.15")
    env.pop("BEBOX_MMU_603", None)
    env.pop("BEBOX_SHOT_VGA", None)
    return env
