#!/usr/bin/env python3
"""Exercise UART backends and NAT through the emulated machine."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from nat_test import GUEST, dhcp, dhcp_options, ip_payload


def d(op, reg, base, imm):
    return op << 26 | reg << 21 | base << 16 | (imm & 0xffff)


def write_rom(work, words):
    words = [*words, 0x48000000]  # Park after all operations.
    rom = bytearray(0x100 + 4 * len(words))
    struct.pack_into(f">{len(words)}I", rom, 0x100, *words)
    (work / "probe.rom").write_bytes(rom)


def run(binary, work, *args):
    result = subprocess.run(
        [binary, "-headless", "-nosound", "-romdump", "probe.rom",
         "-ram", "16", "-seconds", "0.1", *args],
        cwd=work, capture_output=True, text=True, timeout=25)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


def test_uart(binary, work):
    words = [d(15, 6, 0, 0x8000)]
    for port, value in zip((0x3f8, 0x2f8, 0x388, 0x380), b"ABCD"):
        words += [d(14, 5, 0, value), d(38, 5, 6, port)]
    write_rom(work, words)
    (work / "bebox.cfg").write_text(
        "serial = shared.log\nserial1 = file:first.log\nserial2 = off\n"
        "serial3 = file:third.log\nserial4 = file:fourth.log\n")
    run(binary, work, "-serial3", "file:override.log")
    assert (work / "first.log").read_bytes() == b"A"
    assert (work / "shared.log").read_bytes() == b""
    assert (work / "override.log").read_bytes() == b"C"
    assert (work / "fourth.log").read_bytes() == b"D"
    assert not (work / "third.log").exists()


def test_nat(binary, work):
    frame = dhcp(1)
    words = [d(15, 6, 0, 0x8000)]

    def nic_write(register, value):
        words.extend([d(14, 5, 0, value), d(38, 5, 6, 0xe0 + register)])

    def remote_dma(address, size):
        for register, value in ((8, address & 0xff), (9, address >> 8),
                                (10, size & 0xff), (11, size >> 8)):
            nic_write(register, value)

    # Configure the PCI I/O decode, choose the receive ring, and transmit.
    for reg, value in ((0x10, 0xe1), (4, 1)):
        words.extend([d(15, 5, 0, reg << 8 | 0x78), d(24, 5, 5, 0x80),
                      d(36, 5, 6, 0xcf8), d(15, 5, 0, value << 8),
                      d(36, 5, 6, 0xcfc)])
    for reg, value in ((3, 0x7f), (0xc, 4), (0, 0x61), (7, 0x46), (0, 0x21)):
        nic_write(reg, value)
    remote_dma(0x4000, len(frame))
    for byte in frame:
        nic_write(0x10, byte)
    for reg, value in ((4, 0x40), (5, len(frame) & 0xff), (6, len(frame) >> 8), (0, 0x26)):
        nic_write(reg, value)
    # Wait for the NIC interrupt status and read ring page 0x46 through the ASIC.
    words.extend([d(34, 5, 6, 0xe7), d(28, 5, 5, 1), 0x4182fff8])
    remote_dma(0x4604, 1024)
    for i in range(1024):
        words.extend([d(34, 5, 6, 0xf0), d(38, 5, 0, 0x3000 + i)])
    write_rom(work, words)

    logs = run(binary, work, "-noconfig", "-nat", "-dumpram", "network.ram")
    assert "NAT/DHCP on 10.0.2.0/24" in logs, logs
    received = (work / "network.ram").read_bytes()[0x3000:0x3400]
    packet = ip_payload(received, 17)
    assert packet is not None, received[:64].hex()
    payload = packet[2][8:]
    assert payload[16:20] == GUEST
    assert dhcp_options(payload)[53] == b"\x02"


if __name__ == "__main__":
    executable = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="blink603-host-") as directory:
        work = Path(directory)
        if sys.argv[2] == "nat":
            test_nat(executable, work)
        else:
            test_uart(executable, work)
