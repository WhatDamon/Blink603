"""Check guest RTL8029 address decoding, paged registers and remote DMA."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def make_rom(case):
    rom = bytearray(0x200000)
    rom[0x20:0x28] = b"FAKEBOOT"
    words = [0x38C04000]
    readings = 0

    def load(reg, value):
        words.extend((0x3C000000 | reg << 21 | (value >> 16),
                      0x60000000 | reg << 21 | reg << 16 | (value & 0xFFFF)))

    def store(address, value, instruction):
        load(5, address)
        load(3, value)
        words.append(instruction)

    def config(reg, value):
        for port, word in ((0xCF8, 0x80007800 | reg), (0xCFC, value)):
            store(0x80000000 + port, int.from_bytes(struct.pack("<I", word), "big"), 0x90650000)

    def read(port):
        nonlocal readings
        load(5, 0x80000000 + port)
        words.extend((0x88850000, 0x98860000 | readings))
        readings += 1

    def out(reg, value):
        store(0x800000E0 + reg, value, 0x98650000)

    def page():
        for reg in range(16):
            read(0xE0 + reg)

    if case == "bar":
        read(0xE0)
        config(4, 1)
        read(0xE0)
        config(0x10, 0x341)
        read(0xE0)
        read(0x340)
        store(0x80000340, 0x22, 0x98650000)
        read(0x340)
        config(4, 0)
        read(0x340)
    else:
        config(0x10, 0xE1)
        config(4, 1)
        page()
        out(0, 0x22)
        for reg, value in ((1, 0x46), (2, 0x48), (3, 0x44), (4, 0x45),
                           (0xC, 255), (0xD, 255), (0xE, 255), (0xF, 0)):
            out(reg, value)
        page()
        out(0, 0xA2)
        page()
        out(0, 0x22)
        out(7, 0xFF)
        for reg, value in ((8, 0xFF), (9, 0x47), (10, 2), (11, 0)):
            out(reg, value)
        for value in (0x27, 0x56, 0x99):
            out(0x10, value)
            for reg in (8, 9, 7):
                read(0xE0 + reg)
        for reg, value in ((8, 0xFF), (9, 0x47), (10, 2), (11, 0)):
            out(reg, value)
        for _ in range(3):
            read(0xF0)
        out(0, 0x21)
        out(7, 0x80)
        for port in (0xE7, 0xF8, 0xE0, 0xE7):
            read(port)

    words.append(0x48000000)
    struct.pack_into(f">{len(words)}I", rom, 0x100, *words)
    return rom


def main():
    binary = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        with (work / "blank.img").open("wb") as disk:
            disk.truncate(1 << 20)
        for case in ("bar", "registers"):
            (work / "probe.rom").write_bytes(make_rom(case))
            command = [binary, "-noconfig", "-headless", "-nosound", "-net", "-seconds", "0.01",
                       "-romdump", "probe.rom", "-hd0", "blank.img", "-dumpram", "net.ram"]
            result = subprocess.run(command, cwd=work, text=True, capture_output=True, timeout=30)
            if result.returncode:
                sys.exit(result.stdout + result.stderr)
            with (work / "net.ram").open("rb") as ram:
                ram.seek(0x4000)
                actual = ram.read(6 if case == "bar" else 64)
            if case == "bar":
                # Only the assigned I/O base is visible with PCI I/O enabled.
                assert actual[:3] == bytes([0xff] * 3), actual
                assert actual[3:5] == bytes([0x21, 0x22]), actual
                assert actual[5] == 0xff, actual
            else:
                assert actual[0] & 1 and actual[7] & 0x80, actual
                assert actual[17:21] == bytes([0, 0, 0x44, 0]), actual
                assert actual[32:37] == bytes([0xa2, 0x46, 0x48, 0, 0x45]), actual
                # Remote DMA wraps 0x47ff to ring start 0x4600, then signals completion.
                assert actual[48:54] == bytes([0, 0x46, 0, 1, 0x46, 0x40]), actual
                assert actual[57:60] == bytes([0x27, 0x56, 0xff]), actual
                # Reading the reset port stops the controller and sets ISR.RST.
                assert actual[62] & 1 and actual[63] & 0x80, actual


if __name__ == "__main__":
    main()
