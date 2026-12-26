"""Capture a synthetic guest just before its second write to RAM."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

binary = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    rom = bytearray(0x200)
    struct.pack_into('>6I', rom, 0x100, 0x38600011, 0x38802000, 0x90640000,
                     0x38600022, 0x90640000, 0x48000000)
    (work / 'probe.rom').write_bytes(rom)
    args = [binary, '-noconfig', '-headless', '-nosound', '-romdump', 'probe.rom', '-seconds', '0.02']
    run = subprocess.run(args + ['-v', '-dumpat', 'fff00110,before.ram', '-dumpram', 'after.ram'],
                         cwd=work, capture_output=True, text=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    assert 'slice rotation, 1000 clocks per CPU' in run.stderr, run.stderr
    assert run.stdout.count('dumpat: cpu0 reached fff00110') == 1, run.stdout
    assert (work / 'before.ram').read_bytes()[0x2000:0x2004] == bytes.fromhex('00000011')
    assert (work / 'after.ram').read_bytes()[0x2000:0x2004] == bytes.fromhex('00000022')
    assert 'r3  00000022' in (work / 'before.ram.txt').read_text()
    bad = subprocess.run(args + ['-dumpat', 'fff00111,bad.ram'], cwd=work,
                         capture_output=True, text=True, timeout=30)
    assert bad.returncode == 2 and not (work / 'bad.ram').exists(), bad.stderr
    traced = subprocess.run(args + ['-tracepc', 'fff00108', '-tracelimit', '2'], cwd=work,
                            capture_output=True, text=True, timeout=30, check=True)
    lines = [line for line in traced.stdout.splitlines() if line.startswith('cpu0 fff')]
    assert len(lines) == 2, traced.stdout
    assert lines[0].startswith('cpu0 fff00108: 90640000  '), lines[0]
    assert lines[1].startswith('cpu0 fff0010c: 38600022  '), lines[1]
    assert all('r3=00000011 r4=00002000 r2=00000000' in line for line in lines), lines
    for mode in (['-slice', '0'], ['-slice', '1000']):
        patched = subprocess.run(args + mode + ['-hook', 'fff00110,r3,abcd1234',
                                                '-dumpram', 'hooked.ram'], cwd=work,
                                 capture_output=True, text=True, timeout=30)
        assert patched.returncode == 0, patched.stdout + patched.stderr
        assert (work / 'hooked.ram').read_bytes()[0x2000:0x2004] == bytes.fromhex('abcd1234')
    for malformed in ('fff00111,r3,abcd', 'fff00110,r32,abcd', 'fff00110,r3,100000000'):
        bad = subprocess.run(args + ['-hook', malformed], cwd=work,
                             capture_output=True, text=True, timeout=30)
        assert bad.returncode == 2 and 'expects' in bad.stderr, bad.stderr

    # Both secondary releases must execute the firmware vector with reset
    # registers. The first visit deliberately leaves r7 nonzero.
    reset_rom = bytearray(0x200000)
    reset_rom[0x20:0x28] = b'FAKEBOOT'
    code = [0x3ca07fff, 0x60a5f3f0, 0x80850000, 0x74840200, 0]
    branch = len(code) - 1
    for value in (0xa0000000, 0x20000000, 0xa0000000):
        code.extend((0x3ca07fff, 0x60a5f4f0, 0x3c600000 | value >> 16, 0x90650000,
                     0x38801f40, 0x7c8903a6, 0x42000000))
    code.append(0x48000000)
    code[branch] = 0x40820000 | ((len(code) - branch) * 4)
    code.extend((0x38802000, 0x80640000, 0x38630001, 0x90640000, 0x5463103a, 0x7cc000a6,
                 0x7d032214, 0x90e80000, 0x90c80008, 0x38e01234, 0x48000000))
    struct.pack_into(f'>{len(code)}I', reset_rom, 0x100, *code)
    (work / 'cpu1-reset.rom').write_bytes(reset_rom)
    subprocess.run([binary, '-noconfig', '-headless', '-nosound', '-romdump', 'cpu1-reset.rom',
                    '-seconds', '0.01', '-dumpram', 'smp.ram'], cwd=work,
                   capture_output=True, text=True, check=True, timeout=30)
    result = (work / 'smp.ram').read_bytes()[0x2000:0x2018]
    assert result == struct.pack('>6I', 2, 0, 0, 0x40, 0x40, 0), result.hex()

    # CPU0 releases CPU1 twice. Each release must diagnose the original instruction.
    fault = 0x100 + (len(code) - 1) * 4
    struct.pack_into('>I', reset_rom, fault, 0x04000000)
    (work / 'fault.rom').write_bytes(reset_rom)
    for interval in ('0', '37'):
        failed_cpu = subprocess.run(
            [binary, '-noconfig', '-headless', '-nosound', '-romdump', 'fault.rom',
             '-seconds', '0.01', '-slice', interval], cwd=work,
            capture_output=True, text=True, check=True, timeout=30)
        assert f'cpu1 stopped: pc={0xfff00000 + fault:08x} instruction=04000000 msr=00000040' in failed_cpu.stderr, failed_cpu.stderr
        assert 'cpu1=stopped' in failed_cpu.stdout and 'illegal=2' in failed_cpu.stdout, failed_cpu.stdout

        strict = subprocess.run(
            [binary, '-noconfig', '-headless', '-nosound', '-romdump', 'fault.rom',
             '-seconds', '0.01', '-slice', interval, '-stoponcpu1fault'], cwd=work,
            capture_output=True, text=True, timeout=30)
        assert strict.returncode == 1 and 'illegal=1' in strict.stdout, strict

    # Enter ROM, install a small RAM stub, then run its ROM reads and writes.
    tracing_rom = bytearray(0x4010)
    tracing_rom[0x20:0x28] = b'TRACEPRO'
    tracing_rom[0x4000:0x4004] = b'DATA'
    struct.pack_into('>14I', tracing_rom, 0x100,
                     0x3c60fff0, 0x60634000, 0x38802000,
                     0x3ca080c3, 0x60a50000, 0x90a40000,
                     0x3ca090c3, 0x60a50004, 0x90a40004,
                     0x3ca04800, 0x60a50000, 0x90a40008, 0x7c8903a6, 0x4e800420)
    (work / 'trace.rom').write_bytes(tracing_rom)
    command = [binary, '-noconfig', '-headless', '-nosound', '-romdump', 'trace.rom',
               '-seconds', '0.001', '-romtrace', 'rom.log']
    run = subprocess.run(command, cwd=work, capture_output=True, text=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    trace = (work / 'rom.log').read_text()
    assert "romtrace: nub 'TRACEPRO'" in trace
    assert 'fff00134 -> 00002000: first run in this 64K block' in trace
    assert 'r4+00 00002000: 80 c3 00 00 90 c3 00 04' in trace
    assert 'cpu0 00002000: read32 fff04000 -> 44415441' in trace
    for offset, value in enumerate(b'DATA'):
        assert f'cpu0 00002004: write8 {0xfff04004 + offset:08x} <- {value:02x}' in trace

    firmware = work / 'firmware'
    firmware.mkdir()
    nub = bytearray(0x4000)
    # Read the first word of main firmware through the high ROM window.
    struct.pack_into('>5I', nub, 0x100, 0x3c60fff0, 0x60634000, 0x80830000,
                     0x90802000, 0x48000000)
    (firmware / 'bootnub.rom').write_bytes(nub)
    (firmware / 'bootmain.rom').write_bytes(b'DEFA')
    (firmware / 'custom.rom').write_bytes(b'WRNG')
    (work / 'custom.rom').write_bytes(b'CUR!')
    launch = [binary, '-noconfig', '-headless', '-nosound', '-rom', 'firmware', '-seconds', '0.02']
    for extra, expected in (([], b'DEFA'), (['-bootmain', 'custom.rom'], b'CUR!')):
        subprocess.run(launch + extra + ['-dumpram', 'firmware.ram'], cwd=work,
                       capture_output=True, text=True, timeout=30, check=True)
        assert (work / 'firmware.ram').read_bytes()[0x2000:0x2004] == expected
    missing = subprocess.run(launch + ['-bootmain', 'absent.rom'], cwd=work,
                             capture_output=True, text=True, timeout=30)
    assert missing.returncode == 1 and 'cannot open absent.rom' in missing.stderr
