#!/usr/bin/env python3
"""Read a generated FAT16 share over guest IDE and exercise writeback and resume."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def d(op, rd, ra, immediate):
    return op << 26 | rd << 21 | ra << 16 | (immediate & 0xffff)


def make_rom(code):
    rom = bytearray(0x200000)
    rom[0x20:0x28] = b'FAKEBOOT'
    struct.pack_into(f'>{len(code)}I', rom, 0x100, *code)
    return rom


def rom_program():
    code = [d(15, 3, 0, 0x8000), d(15, 6, 0, 1), d(14, 7, 0, 0), d(14, 8, 0, 405)]
    sector_loop = len(code)
    for port, value in ((0x1f6, 0xf0), (0x1f2, 1), (0x1f3, None), (0x1f4, None),
                        (0x1f5, 0), (0x1f7, 0x20)):
        reg = 4
        if port == 0x1f3:
            reg = 7
        elif port == 0x1f4:
            code.append(0x54e4c63e)  # srwi r4,r7,8
        else:
            code.append(d(14, 4, 0, value))
        code.append(d(38, reg, 3, port))
    code.extend((d(14, 4, 0, 256), 0x7c8903a6))  # mtctr r4
    data_loop = len(code)
    code.extend((d(40, 4, 3, 0x1f0), d(44, 4, 6, 0), d(14, 6, 6, 2)))
    code.append(0x42000000 | ((data_loop - len(code)) * 4 & 0xfffc))
    code.extend((d(14, 7, 7, 1), d(13, 8, 8, -1)))
    code.append(0x40820000 | ((sector_loop - len(code)) * 4 & 0xfffc))
    code.append(0x48000000)
    return make_rom(code)


def write_sector_rom(lba, contents):
    code = [d(15, 3, 0, 0x8000)]
    for port, value in ((0x1f6, 0xf0 | (lba >> 24)), (0x1f2, 1),
                        (0x1f3, lba & 255), (0x1f4, (lba >> 8) & 255),
                        (0x1f5, (lba >> 16) & 255), (0x1f7, 0x30)):
        code.extend((d(14, 4, 0, value), d(38, 4, 3, port)))
    for value, in struct.iter_unpack('>H', contents):
        code.extend((d(14, 4, 0, value), d(44, 4, 3, 0x1f0)))
    return make_rom(code + [0x48000000])


with tempfile.TemporaryDirectory() as temporary:
    work = Path(temporary)
    binary = Path(sys.argv[1]).resolve()
    (work / 'shared/sub').mkdir(parents=True)
    (work / 'shared/Long file name.txt').write_bytes(b'hello\n')
    (work / 'shared/sub/b.txt').write_bytes(b'nested\n')
    (work / 'probe.rom').write_bytes(rom_program())
    with (work / 'blank.img').open('wb') as disk:
        disk.truncate(1 << 20)
    result = subprocess.run([binary, '-noconfig', '-headless', '-nosound', '-seconds', '1',
                             '-romdump', 'probe.rom', '-hd0', 'blank.img', '-share', 'shared',
                             '-sharefree', '16', '-dumpram', 'probe.ram'], cwd=work,
                            capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    assert '33264 sectors (16 MB)' in result.stdout, result.stdout
    with (work / 'probe.ram').open('rb') as ram:
        ram.seek(1 << 16)
        sectors = bytearray(ram.read(405 * 512))
    assert sectors[510:512] == b"\x55\xaa"
    partition = struct.unpack_from("<I", sectors, 454)[0]
    boot = partition * 512
    sector_size, cluster_sectors, reserved, fats, root_entries = struct.unpack_from(
        "<HBHBH", sectors, boot + 11
    )
    assert sector_size == 512 and cluster_sectors > 0
    assert sectors[boot + 510:boot + 512] == b"\x55\xaa"
    sectors_per_fat = struct.unpack_from("<H", sectors, boot + 22)[0]
    root_sector = partition + reserved + fats * sectors_per_fat
    first_data_sector = root_sector + (root_entries * 32 + 511) // 512

    def directory_entry(lba, name, attribute):
        entries = sectors[lba * 512:(lba + 1) * 512]
        for offset in range(0, len(entries), 32):
            entry = entries[offset:offset + 32]
            if entry[0] == 0:
                break
            if entry[:11] == name and entry[11] & attribute:
                return struct.unpack_from("<HI", entry, 26)
        raise AssertionError(f"missing FAT directory entry {name!r}")

    def cluster_offset(cluster):
        return (first_data_sector + (cluster - 2) * cluster_sectors) * 512

    root_file, root_size = directory_entry(root_sector, b"LONGFI~1TXT", 0x20)
    folder, _ = directory_entry(root_sector, b"SUB~1      ", 0x10)
    nested_file, nested_size = directory_entry(cluster_offset(folder) // 512, b"B~1     TXT", 0x20)
    offset = cluster_offset(root_file)
    nested_offset = cluster_offset(nested_file)
    assert sectors[offset:offset + root_size] == b"hello\n"
    assert sectors[nested_offset:nested_offset + nested_size] == b"nested\n"
    assert not (work / 'bebox_share.img').exists()

    # An IDE slave synthesized from a shared directory must be checkpointable.
    common = [binary, '-noconfig', '-headless', '-nosound', '-hd0', 'blank.img',
              '-share', 'shared', '-sharefree', '16']

    def launch(*args):
        return subprocess.run([*common, *args], cwd=work, capture_output=True,
                              text=True, timeout=30)

    result = launch('-romdump', 'probe.rom', '-seconds', '1', '-suspend')
    assert result.returncode == 0, result.stdout + result.stderr
    checkpoint = work / 'bebox.sav'
    saved_bytes = checkpoint.read_bytes()
    result = launch('-resume', checkpoint.name, '-seconds', '1', '-dumpram', 'resumed.ram')
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'state: resumed native checkpoint' in result.stdout
    assert (work / 'resumed.ram').read_bytes() == (work / 'probe.ram').read_bytes()

    # A same-size host edit must also reject resuming the old guest volume.
    host_file = work / 'shared/Long file name.txt'
    host_file.write_bytes(b'other\n')
    result = launch('-resume', checkpoint.name, '-seconds', '1')
    assert result.returncode != 0, result.stdout + result.stderr
    assert 'cannot restore' in result.stderr
    assert checkpoint.read_bytes() == saved_bytes
    assert host_file.read_bytes() == b'other\n'

    # Keep pending guest writes in the checkpoint until a resumed machine exits.
    host_file.write_bytes(b'hello\n')
    lba, within = divmod(offset, 512)
    changed = bytearray(sectors[512 * lba:512 * (lba + 1)])
    changed[within:within + 6] = b'fresh\n'
    (work / 'write.rom').write_bytes(write_sector_rom(lba, changed))
    result = launch('-romdump', 'write.rom', '-seconds', '1', '-suspend')
    assert result.returncode == 0, result.stdout + result.stderr
    assert host_file.read_bytes() == b'hello\n'
    (work / 'bebox.cfg').write_text('hd0 = blank.img\nshare = shared\nsharefree = 16\n'
                                   'seconds = 0\nnosound = yes\n')
    result = subprocess.run([binary, "-local"], cwd=work, capture_output=True, text=True,
                            timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'state: resumed native checkpoint' in result.stdout
    assert not checkpoint.exists()
    assert host_file.read_bytes() == b'fresh\n'
    assert (work / 'shared/sub/b.txt').read_bytes() == b'nested\n'

    # An interrupted guest format leaves a disk the host cannot merge.
    (work / 'format.rom').write_bytes(write_sector_rom(partition, bytes(512)))
    result = launch('-romdump', 'format.rom', '-seconds', '1')
    assert result.returncode != 0 and 'could not merge' in result.stderr, result.stdout + result.stderr
    recovered, = work.glob('bebox-share-recovery-*.img')
    with recovered.open('rb') as disk:
        disk.seek(partition * 512)
        assert disk.read(512) == bytes(512)
    assert host_file.read_bytes() == b'fresh\n'
