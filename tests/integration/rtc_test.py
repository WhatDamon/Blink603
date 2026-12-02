#!/usr/bin/env python3
"""Exercise RTC register readbacks, periodic interrupts, and CMOS persistence."""

import argparse
import struct
import tempfile
from pathlib import Path

from _integration import entrypoint, require, run_guest


def make_rom():
    code = [0x3c608000, 0x38c04000]  # ISA ports in r3 and readback buffer in r6.
    count = 0

    def output(port, value):
        code.extend([0x38800000 | value, 0x98830000 | port])

    def read_port(port):
        nonlocal count
        code.extend([0x88830000 | port, 0x98860000 | count])
        count += 1

    def read_register(reg):
        output(0x70, reg)
        read_port(0x71)

    for reg in (0x0a, 0x0a, 0x0d, 0x11):
        read_register(reg)
    output(0x71, 0x5a)
    read_register(0x11)
    output(0x70, 0x0b)
    output(0x71, 0x42)  # Enable periodic IRQ.
    read_register(0x0c)
    code.extend([0x3ca00001, 0x60a586a0, 0x7ca903a6, 0x42000000])  # bdnz x 100000
    read_register(0x0c)
    read_register(0x0c)
    output(0x70, 0x0b)
    output(0x71, 0x82)  # Inhibit calendar updates.
    read_register(0)
    output(0x71, 0x77)  # Seconds is not writable.
    read_register(0)
    output(0x72, 0x91)  # Mirrored index, with high bit masked.
    output(0x75, 0x5a)  # Mirrored data.
    for port in (0x70, 0x74, 0x71, 0x77, 0x73, 0x76, 0x78):
        read_port(port)
    code.append(0x48000000)

    rom = bytearray(0x200000)
    rom[0x20:0x28] = b"FAKEBOOT"
    struct.pack_into(f">{len(code)}I", rom, 0x100, *code)
    return rom


def check_rtc(binary, work):
    (work / "probe.bin").write_bytes(make_rom())
    with (work / "blank.img").open("wb") as disk:
        disk.truncate(1 << 20)
    nvram = bytearray(range(114))
    (work / "bebox_nvram.bin").write_bytes(nvram)
    run_guest(binary, work, ("-noconfig", "-headless", "-nosound", "-seconds", "1",
                             "-romdump", "probe.bin", "-hd0", "blank.img",
                             "-dumpram", "rtc.ram", "-v"), log="rtc.log")

    with (work / "rtc.ram").open("rb") as dump:
        dump.seek(0x4000)
        readings = dump.read(17)

    def check(start, expected, label):
        actual = readings[start:start + len(expected)]
        require(actual == expected, f"{label}: got {actual.hex(' ')}, expected {expected.hex(' ')}")

    check(0, bytes((0x26 | 0x80, 0x26, 0x80)), "status A UIP toggle and status D valid RAM")
    cmos_index = 0x11
    check(3, bytes((nvram[cmos_index - 0x0e], 0x5a)), "CMOS load and write")
    check(5, bytes((0, 0x80 | 0x40, 0)), "periodic flag and IRQ cleared by reading status C")
    check(8, bytes(2), "inhibited seconds register ignored data write")
    check(10, bytes((cmos_index, cmos_index, 0x5a, 0x5a, 0x5a, cmos_index, 0xff)),
          "mirrored RTC ports and unmapped port 0x78")

    nvram[cmos_index - 0x0e] = 0x5a
    require((work / "bebox_nvram.bin").read_bytes() == nvram,
            "CMOS write did not persist with all other NVRAM bytes unchanged")
    log = (work / "rtc.log").read_text(errors="replace")
    asserted = log.find("irq: bit 15 on")
    require(asserted >= 0 and log.find("irq: bit 15 off", asserted) > asserted,
            "RTC IRQ assertion and acknowledgement were not observed in order")
    print("rtc: 17 register readbacks, IRQ transitions, and 114 NVRAM bytes verified")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="blink-rtc-") as temp:
        check_rtc(args.executable.resolve(), Path(temp))


if __name__ == "__main__":
    entrypoint(main)
