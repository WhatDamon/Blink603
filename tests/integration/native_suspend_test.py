#!/usr/bin/env python3
"""Check restart from a native save with its ROM, RAM and device state."""
import os
import resource
import signal
import socket
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def run(binary, work, *args, ok=True, status=None):
    result = subprocess.run([binary, *args], cwd=work, text=True, capture_output=True,
                            env=dict(os.environ, SDL_VIDEO_DRIVER='dummy'), timeout=30)
    assert (result.returncode == 0) == ok, result.stdout + result.stderr
    if status is not None:
        assert result.returncode == status, (result.returncode, result.stdout + result.stderr)
    return result.stdout + result.stderr


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    binary = str(Path(sys.argv[1]).resolve())
    rom = bytearray(0x200)
    # The reset path increments RAM[0x2000] once, then parks at 0xfff00110.
    struct.pack_into('>5I', rom, 0x100, 0x38602000, 0x80830000, 0x38840001,
                     0x90830000, 0x48000000)
    (work / 'probe.rom').write_bytes(rom)
    run(binary, work, '-noconfig', '-headless', '-nosound', '-romdump', 'probe.rom',
        '-ram', '16', '-bbvideo', '-voodoo', '-seconds', '1', '-slice', '37',
        '-suspend', '-dumpram', 'first.ram')
    save = work / 'bebox.sav'
    original = save.read_bytes()
    assert original[:8] == b'BeBoxPrt'

    def limit_checkpoint_size():
        resource.setrlimit(resource.RLIMIT_FSIZE, (1024, 1024))
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)

    limited = subprocess.run(
        [binary, '-noconfig', '-headless', '-nosound', '-romdump', 'probe.rom',
         '-ram', '16', '-seconds', '0', '-suspend'],
        cwd=work, text=True, capture_output=True, timeout=10, preexec_fn=limit_checkpoint_size,
    )
    assert limited.returncode == 1 and 'cannot suspend' in limited.stderr, limited.stderr
    assert save.read_bytes() == original
    assert not list(work.glob('bebox.sav.*'))
    def limit_export_size():
        resource.setrlimit(resource.RLIMIT_FSIZE, (16, 16))
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)

    for option, name in (('-dumpram', 'limited.ram'), ('-shot', 'limited.ppm')):
        target = work / name
        target.write_bytes(b'previous output')
        failed = subprocess.run(
            [binary, '-noconfig', '-headless', '-nosound', '-romdump', 'probe.rom',
             '-ram', '16', '-seconds', '0', option, name],
            cwd=work, text=True, capture_output=True, timeout=10, preexec_fn=limit_export_size)
        assert failed.returncode == 1 and option in failed.stderr, failed
        assert target.read_bytes() == b'previous output'
        assert not list(work.glob('.blink603-export.*'))

    version = struct.unpack_from('<I', original, 8)[0]
    for name, header in (('older.sav', original[:8] + struct.pack('<I', version - 1)),
                         ('foreign.sav', b'BeBoxSav' + struct.pack('<I', 1))):
        incompatible = work / name
        incompatible.write_bytes(header + original[12:])
        output = run(binary, work, '-noconfig', '-headless', '-seconds', '0',
                     '-resume', name, ok=False)
        assert 'unsupported native checkpoint' in output, output
        assert incompatible.read_bytes() == header + original[12:]
    assert (work / 'first.ram').read_bytes()[0x2000:0x2004] == b'\0\0\0\1'
    (work / 'probe.rom').unlink()
    output = run(binary, work, '-noconfig', '-headless', '-nosound', '-seconds', '1', '-v',
                 '-resume', 'bebox.sav', '-dumpram', 'second.ram')
    assert 'pc=fff00110' in output and '1.00 emulated s' in output
    assert 'slice rotation, 37 clocks per CPU' in output, output
    assert 'bbvideo: inactive, fills=0' in output, output
    assert (work / 'first.ram').read_bytes() == (work / 'second.ram').read_bytes()
    output = run(binary, work, '-noconfig', '-headless', '-nosound', '-seconds', '0',
                 '-resume', 'bebox.sav', '-slice', '0')
    assert 'instruction stepping' in output, output
    assert save.read_bytes() == original
    config = work / 'bebox.cfg'
    (work / 'name').write_text('Resume test\n')
    config.write_text('seconds = 0\nnosound = yes\nserial1 = device:missing-tty\n')
    output = run(binary, work, '-local', ok=False)
    assert 'cannot open serial port 1 backend' in output, output
    assert save.read_bytes() == original, 'failed host initialization removed the checkpoint'
    run(binary, work, '-instance-resume', str(work), ok=False, status=45)
    assert save.read_bytes() == original
    for flag in ('-resume-win32', '-import-beboxsav', '-nojit', '-nonojit'):
        output = run(binary, work, '-noconfig', '-headless', flag, save.name, ok=False)
        assert flag not in run(binary, work, '-noconfig', '-h'), output
        assert f'unknown option {flag}' in output.lower(), output

    broken = work / 'truncated.sav'
    broken.write_bytes(original[:-1])
    run(binary, work, '-noconfig', '-headless', '-nosound', '-seconds', '0',
        '-resume', broken.name, ok=False)
    (work / 'bebox.cfg').write_text('seconds = 0\nnosound = yes\ndumpram = automatic.ram\n')
    assert 'pc=fff00110' in run(binary, work, '-local')
    assert not save.exists()
    assert (work / 'first.ram').read_bytes() == (work / 'automatic.ram').read_bytes()

    # Automatic resume with an invalid payload should keep the checkpoint
    # and cold boot with the configured hardware, not the saved hardware.
    save.write_bytes(original[:-1])
    (work / 'fallback.rom').write_bytes(rom)
    (work / 'bebox.cfg').write_text('seconds = 0\nnosound = yes\nram = 32\n'
                                     'romdump = fallback.rom\ndumpram = fallback.ram\n')
    output = run(binary, work, '-local')
    assert 'state: cannot restore bebox.sav' in output, output
    assert 'rom: using dump fallback.rom' in output, output
    assert (work / 'fallback.ram').stat().st_size == 32 * 1024 * 1024
    assert save.read_bytes() == original[:-1]
    # The instance manager's Resume action must never silently cold boot.
    output = run(binary, work, '-instance-resume', str(work), ok=False, status=42)
    assert 'state: cannot restore bebox.sav' in output, output
    assert 'rom: using dump fallback.rom' not in output, output
    assert save.read_bytes() == original[:-1]
    output = run(binary, work, '-instance-cold-start', str(work))
    assert 'rom: using dump fallback.rom' in output, output
    assert save.read_bytes() == original[:-1]
    save.write_bytes((work / 'older.sav').read_bytes())
    run(binary, work, '-instance-resume', str(work), ok=False, status=41)
    save.write_bytes(original)
    output = run(binary, work, '-instance-resume', str(work))
    assert 'state: resumed native checkpoint bebox.sav' in output, output
    assert not save.exists()
    # A replaced path must never start a session with an unconsumed automatic save.
    backup = work / 'backup.sav'
    backup.write_bytes(original)
    save.symlink_to(backup.name)
    output = run(binary, work, '-instance-resume', str(work), ok=False)
    assert save.is_symlink() and backup.read_bytes() == original
    assert 'resumed native checkpoint' not in output
    save.unlink()
    save.mkdir()
    output = run(binary, work, '-local')
    assert 'rom: using dump fallback.rom' in output, output
    assert 'unsupported native checkpoint' not in output, output
    assert save.is_dir()

    disk = work / 'modified.img'
    disk.write_bytes(bytes(1024))
    stamp = 1_700_000_000_100_000_000
    os.utime(disk, ns=(stamp, stamp))
    save.rmdir()
    switches = ('-noconfig', '-headless', '-nosound', '-seconds', '0', '-hd0', disk.name)
    run(binary, work, *switches, '-romdump', 'fallback.rom', '-suspend')
    disk.write_bytes(b'changed' + bytes(1017))
    os.utime(disk, ns=(stamp, stamp + 1_000_000))
    assert 'cannot restore' in run(binary, work, *switches, '-resume', save.name, ok=False)
    disk_checkpoint = save.read_bytes()
    run(binary, work, '-instance-resume', str(work), *switches, ok=False, status=44)
    disk.unlink()
    run(binary, work, '-instance-resume', str(work), *switches, ok=False, status=43)
    assert save.read_bytes() == disk_checkpoint

    original_cd = work / 'original.iso'
    moved_cd = work / 'moved.iso'
    original_cd.write_bytes(bytes(2048))
    optical = ('-noconfig', '-headless', '-nosound', '-seconds', '0', '-scsi3', original_cd.name)
    run(binary, work, *optical, '-romdump', 'fallback.rom', '-suspend')
    optical_checkpoint = save.read_bytes()
    original_cd.rename(moved_cd)
    run(binary, work, '-instance-resume', str(work), *optical, ok=False, status=43)
    assert save.read_bytes() == optical_checkpoint
    moved_cd.rename(original_cd)
    assert 'resumed native checkpoint' in run(binary, work, '-instance-resume', str(work), *optical)
    assert not save.exists()

    empty_cd = ('-noconfig', '-headless', '-nosound', '-seconds', '0', '-scsi3', 'empty-cd')
    run(binary, work, *empty_cd, '-romdump', 'fallback.rom', '-suspend')
    assert 'state: resumed native checkpoint' in run(binary, work, *empty_cd, '-resume', save.name)


def network_rom():
    def d(op, rd, ra, imm):
        return op << 26 | rd << 21 | ra << 16 | (imm & 0xffff)

    # Wait until after the first simulated second, when the emulator suspends.
    target = 9_000_000
    code = [d(15, 4, 0, target >> 16), d(24, 4, 4, target),
            0x7c6c42e6, 0x7c032040, 0x4180fff8,  # mftb; cmplw; blt
            d(15, 6, 0, 0x8000)]

    def nic_write(reg, value):
        code.extend([d(14, 5, 0, value), d(38, 5, 6, 0xe0 + reg)])

    def dma_address(address, length):
        for reg, value in ((8, address & 0xff), (9, address >> 8),
                           (10, length), (11, 0)):
            nic_write(reg, value)

    frame = bytes.fromhex('ffffffffffff02aabbccddee88b5') + bytes(range(46))
    for register, value in ((0x10, 0xe1), (4, 1)):
        code.extend([d(15, 5, 0, register << 8 | 0x78), d(24, 5, 5, 0x80),
                     d(36, 5, 6, 0xcf8), d(15, 5, 0, value << 8), d(36, 5, 6, 0xcfc)])
    for reg, value in ((3, 0x7f), (0x0c, 4), (0, 0x61), (7, 0x46), (0, 0x21)):
        nic_write(reg, value)
    dma_address(0x4000, len(frame))
    for byte in frame:
        nic_write(0x10, byte)
    for reg, value in ((4, 0x40), (5, len(frame)), (6, 0), (0, 0x26)):
        nic_write(reg, value)
    # Wait for PRX. The loopback UDP socket feeds the same frame into page 0x46.
    code.extend([d(34, 5, 6, 0xe7), d(28, 5, 5, 1), 0x4182fff8])
    dma_address(0x4604, len(frame))
    for i in range(len(frame)):
        code.extend([d(34, 5, 6, 0xf0), d(38, 5, 0, 0x3000 + i)])
    code.append(0x48000000)
    rom = bytearray(0x100 + 4 * len(code))
    struct.pack_into(f'>{len(code)}I', rom, 0x100, *code)
    return rom, frame


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    rom, frame = network_rom()
    (work / 'net.rom').write_bytes(rom)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as port_probe:
        port_probe.bind(('127.0.0.1', 0))
        tap = f'127.0.0.1:{port_probe.getsockname()[1]}'
    output = run(binary, work, '-noconfig', '-headless', '-nosound', '-romdump', 'net.rom',
                 '-ram', '16', '-tap', tap, '-seconds', '1', '-suspend', '-dumpram', 'cold.ram')
    assert 'udp bridge on' in output, output
    assert (work / 'cold.ram').read_bytes()[0x3000:0x3000 + len(frame)] == bytes(len(frame))
    (work / 'net.rom').unlink()
    output = run(binary, work, '-noconfig', '-headless', '-nosound', '-seconds', '1',
                 '-tap', tap, '-resume', 'bebox.sav', '-dumpram', 'net.ram')
    assert 'state: resumed native checkpoint' in output and 'udp bridge on' in output, output
    received = (work / 'net.ram').read_bytes()[0x3000:0x3000 + len(frame)]
    assert received == frame, f'restored NE2000 frame: {received.hex()} != {frame.hex()}'
