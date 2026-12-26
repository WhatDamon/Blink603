"""Exercise the DR6 and DR8 file readers using raw volume fixtures."""
from pathlib import Path
import struct
import sys
import tempfile

from _integration import run_guest, require


def check(binary, work, version):
    disk = bytearray(64 * 512)
    struct.pack_into(">I12xIII", disk, 0, version << 16, 1, 63, 512)
    disk[44:48] = b"Test"
    struct.pack_into(">I", disk, 512, 17)

    def entry(block, slot, name, first, count, kind, length):
        struct.pack_into(">64sIII8xI", disk, block * 512 + 64 + slot * 128,
                         name, first, count, kind, length)

    entry(17, 0, b"system", 33, 0, 0xffffffff, 0)
    entry(33, 0, b"Bootscript", 0x80000032, 1, 0, 5)
    disk[50*512:50*512+5] = b"probe"
    entry(33, 1, b"mapped", 51, 2, 0, 517)
    struct.pack_into(">6I", disk, 51*512, 0, 0, 52, 1, 50, 1)
    disk[52*512:53*512] = bytes(range(256)) * 2
    image = work / "test.img"
    image.write_bytes(disk)

    def run(*args, fail=False):
        run_guest(binary, work, ("-noconfig", *args), expect_failure=fail, timeout=5)

    run("-bfsls", "test.img", "/system")
    require("Bootscript" in (work / "run.log").read_text(), "entry missing from chained directory")
    run("-bfsget", "test.img", "system/Bootscript", "startup")
    assert (work / "startup").read_bytes() == b"probe"
    run("-bfsget", "test.img", "vol:0/system/mapped", "copy")
    expected = bytes(range(256)) * 2 + b"probe"
    assert (work / "copy").read_bytes() == expected
    run("-bfsget", "test.img", "system/mapped", "test.img", fail=True)
    assert image.read_bytes() == disk
    struct.pack_into(">I", disk, 51*512 + 16, 64)
    image.write_bytes(disk)
    run("-bfsget", "test.img", "system/mapped", "copy", fail=True)
    assert (work / "copy").read_bytes() == expected
    struct.pack_into(">I", disk, 17*512, 1)
    image.write_bytes(disk)
    run("-bfsls", "test.img", "absent", fail=True)


for generation in (2, 3):
    with tempfile.TemporaryDirectory() as temp:
        check(Path(sys.argv[1]).resolve(), Path(temp), generation)
