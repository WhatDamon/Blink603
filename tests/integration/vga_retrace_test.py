"""Check guest-visible Cirrus input status across display and retrace periods."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def make_rom(programmed=False):
    rom = bytearray(0x200000)
    rom[0x20:0x28] = b"FAKEBOOT"
    words = [0x3CA08000, 0x38C04000]  # PCI I/O base and destination.

    def sample(start, end, port=0x3DA):
        for index in range(start, end):
            words.extend((0x88850000 | port, 0x98860000 | index))

    def delay(clocks):
        words.extend((0x3C800000 | (clocks >> 16), 0x60840000 | (clocks & 0xFFFF),
                      0x7C8903A6, 0x42000000))  # lis / ori / mtctr / bdnz .

    if programmed:
        def write(port, value):
            words.extend((0x38800000 | value, 0x98850000 | port))

        write(0x3C4, 1)
        write(0x3C5, 1)
        # Cirrus reference timing: 800 dots and 525 lines at the reset VCLK0.
        for index, value in ((0, 95), (2, 80), (3, 4), (5, 0x80),
                             (6, 11), (7, 0x2C), (0x10, 234), (0x11, 12),
                             (0x15, 224), (0x16, 12), (0x17, 0x80)):
            write(0x3D4, index)
            write(0x3D5, value)
        sample(0, 4)
        delay(1800)
        sample(4, 8)
        delay(500)
        sample(8, 12)
        delay(1_037_200)
        sample(12, 16)
        delay(10_000)
        sample(16, 20)
    else:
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


def run_probe(binary, work, rom, count, cpu_slice="1000"):
    (work / "probe.rom").write_bytes(rom)
    run = subprocess.run(
        [binary, "-noconfig", "-headless", "-nosound", "-seconds", "0.04",
         "-romdump", "probe.rom", "-hd0", "blank.img", "-dumpram", "vga.ram",
         "-slice", cpu_slice],
        cwd=work, text=True, capture_output=True, timeout=30,
    )
    if run.returncode:
        sys.exit(run.stdout + run.stderr)
    with (work / "vga.ram").open("rb") as ram:
        ram.seek(0x4000)
        actual = ram.read(count)
    assert len(actual) == count
    return actual


binary = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    with (work / "blank.img").open("wb") as disk:
        disk.truncate(1 << 20)
    actual = run_probe(binary, work, make_rom(), 49)
    assert actual[36] == 0xff, "the inactive monochrome status port must be unmapped"
    assert not any(sample & 8 for sample in actual[37:41]), actual
    assert all(sample & 8 for sample in actual[41:45]), actual
    assert not any(sample & 8 for sample in actual[45:49]), actual
    assert {sample & 1 for sample in actual[37:41]} == {0, 1}, actual

    programmed = make_rom(programmed=True)
    for cpu_slice in ("0", "1000"):
        actual = run_probe(binary, work, programmed, 20, cpu_slice)
        # Active, horizontal blank, active again, vertical sync, vertical blank.
        assert actual == bytes([0] * 4 + [1] * 4 + [0] * 4 + [9] * 4 + [1] * 4), actual
