"""Check guest-visible Cirrus input status across display and retrace periods."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def make_rom():
    rom = bytearray(0x200000)
    rom[0x20:0x28] = b"FAKEBOOT"
    words = [0x3CA08000, 0x38C04000]  # PCI I/O base and destination.

    def sample(start, end, port=0x3DA):
        for index in range(start, end):
            words.extend((0x88850000 | port, 0x98860000 | index))

    def delay(clocks):
        words.extend((0x3C800000 | (clocks >> 16), 0x60840000 | (clocks & 0xFFFF),
                      0x7C8903A6, 0x42000000))  # lis / ori / mtctr / bdnz .

    sample(0, 36)
    sample(36, 37, 0x3BA)
    delay(100_000)
    sample(37, 41)
    delay(1_025_000)
    sample(41, 45)
    delay(100_000)
    sample(45, 49)
    words.append(0x48000000)
    struct.pack_into(f">{len(words)}I", rom, 0x100, *words)
    return rom


binary = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    (work / "probe.rom").write_bytes(make_rom())
    with (work / "blank.img").open("wb") as disk:
        disk.truncate(1 << 20)
    run = subprocess.run([binary, "-noconfig", "-headless", "-nosound", "-seconds", "0.04",
                          "-romdump", "probe.rom", "-hd0", "blank.img", "-dumpram", "vga.ram"],
                         cwd=work, text=True, capture_output=True, timeout=30)
    if run.returncode:
        sys.exit(run.stdout + run.stderr)
    with (work / "vga.ram").open("rb") as ram:
        ram.seek(0x4000)
        actual = ram.read(49)
    assert len(actual) == 49
    assert actual[36] == 0xff, "the inactive monochrome status port must be unmapped"
    assert not any(sample & 8 for sample in actual[37:41]), actual
    assert all(sample & 8 for sample in actual[41:45]), actual
    assert not any(sample & 8 for sample in actual[45:49]), actual
    assert {sample & 1 for sample in actual[37:41]} == {0, 1}, actual
