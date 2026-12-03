#!/usr/bin/env python3
"""Verify raw 512-byte CD-sector extraction."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

binary = Path(sys.argv[1]).resolve()
fixture = Path(sys.argv[2]).resolve()
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)

    def extract(image, first, count, output="result.img", status=0):
        result = subprocess.run([binary, "-noconfig", "-cdextract", image,
                                 first, count, output], cwd=work,
                                capture_output=True, text=True, timeout=10)
        assert result.returncode == status, result.stdout + result.stderr
        return result

    sectors = [bytes([i]) * 512 for i in range(12)]
    cooked = b"".join(sectors)
    (work / "disc.iso").write_bytes(cooked)
    (work / "disc.img").write_bytes(cooked)
    sync = b"\x00" + b"\xff" * 10 + b"\x00"
    for mode, gap in ((1, 0), (2, 8)):
        raw = b"".join(sync + bytes([0, 2, i // 2048, mode]) + b"\x99" * gap +
                       cooked[i:i + 2048] + b"\xcc" * (288 - gap)
                       for i in range(0, len(cooked), 2048))
        (work / f"raw{mode}.bin").write_bytes(raw)
    (work / "disc.cue").write_text(
        'FILE "raw1.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:01\n')

    for image, first, blocks, stride, offset, expected in (
        ("disc.iso", "0x3", 3, 2048, 0, sectors[3:5]),
        ("disc.img", "3", 3, 2048, 0, sectors[3:5]),
        ("raw1.bin", "3", 3, 2352, 16, sectors[3:5]),
        ("raw2.bin", "3", 3, 2352, 24, sectors[3:5]),
        ("disc.cue", "3", 2, 2352, 16, sectors[7:9]),
    ):
        result = extract(image, first, "2")
        assert result.stdout.splitlines() == [
            f"cd: {image}: {blocks} blocks of 2048 bytes ({stride} byte sectors, data at +{offset})",
            "2 sectors written to result.img",
        ]
        assert (work / "result.img").read_bytes() == b"".join(expected)

    for first, count, expected in (("11", "3", sectors[11:]), ("12", "1", []), ("0", "0", [])):
        assert f"{len(expected)} sectors written to result.img" in extract("disc.iso", first, count).stdout
        assert (work / "result.img").read_bytes() == b"".join(expected)

    missing = extract("missing.iso", "3", "2", "missing.out", status=1)
    assert "cannot open missing.iso or missing.out" in missing.stderr
    assert not (work / "missing.out").exists()
    extract("disc.iso", "-1", "2", status=2)
    extract("disc.iso", "4294967296", "2", status=2)
    extract("disc.iso", "0", "1", "disc.iso", status=1)
    assert (work / "disc.iso").read_bytes() == cooked

    (work / "other.bin").write_bytes(cooked)
    (work / "split.cue").write_text(
        'FILE "disc.img" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n'
        'FILE "other.bin" BINARY\n  TRACK 02 MODE1/2048\n    INDEX 01 00:00:00\n')
    os.link(work / "other.bin", work / "other-copy.img")
    extract("split.cue", "0", "1", "other-copy.img", status=1)
    assert (work / "other.bin").read_bytes() == cooked

    media = work / "bfs.img"
    subprocess.run([fixture, "--write-boot-image", media], check=True, timeout=10)
    original = media.read_bytes()
    kernel = "/beos/system/kernel_joe"
    for destination, status in (("kernel", 0), ("bfs.img", 1)):
        result = subprocess.run([binary, "-noconfig", "-bfsget", media, kernel, destination],
                                cwd=work, capture_output=True, text=True, timeout=10)
        assert result.returncode == status, result.stdout + result.stderr
    assert (work / "kernel").read_bytes() == b"Joy!"
    assert media.read_bytes() == original
    for path, status in (("/beos/system/../system/kernel_joe", 0),
                         ("/beos/system/kernel_joe/../kernel_joe", 1)):
        result = subprocess.run([binary, "-noconfig", "-bfsget", media, path, "kernel"],
                                cwd=work, capture_output=True, text=True, timeout=10)
        assert result.returncode == status, result.stdout + result.stderr
        assert (work / "kernel").read_bytes() == b"Joy!"
