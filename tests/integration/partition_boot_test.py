"""Exercise partition discovery through BFS tools and firmware-free boot."""
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

BINARY = Path(sys.argv[1]).resolve()
SOURCE = Path(sys.argv[2]).resolve()
if not SOURCE.is_file():
    sys.exit(77)


def run(work, *arguments, success=True):
    result = subprocess.run([BINARY, "-noconfig", *arguments], cwd=work,
                            capture_output=True, text=True, timeout=90)
    output = result.stdout + result.stderr
    assert (result.returncode == 0) == success, output
    return output


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    kernel = "beos/system/kernel_joe"
    run(work, "-bfsget", SOURCE, kernel, "expected")
    expected = (work / "expected").read_bytes()
    size = SOURCE.stat().st_size

    apple = bytearray(16 * 2048)
    struct.pack_into(">HHI", apple, 0, 0x4552, 2048, 16 + size // 2048)
    struct.pack_into(">HHIII", apple, 2048, 0x504d, 0, 2, 1, 2)
    apple[2048 + 48:2048 + 67] = b"Apple_partition_map"
    struct.pack_into(">HHIII", apple, 4096, 0x504d, 0, 2, 16, size // 2048)
    apple[4096 + 48:4096 + 54] = b"Be_BFS"

    def mbr(starts):
        header = bytearray(63 * 512)
        header[510:512] = bytes.fromhex("55aa")
        for index, start in enumerate(starts):
            entry = 446 + 16 * index
            header[entry + 4] = 0xeb
            struct.pack_into("<II", header, entry + 8, start, size // 512)
        return header

    second = 63 + size // 512
    for media, header, volumes in (("apple.iso", apple, 1),
                                    ("partitioned.img", mbr((63, second)), 2),
                                    ("embedded.iso", bytes(32768), 1)):
        volume_size = size
        with (work / media).open("wb") as disk:
            disk.write(header)
            for _ in range(volumes):
                with SOURCE.open("rb") as source:
                    shutil.copyfileobj(source, disk)
            if media == "embedded.iso":
                # The advertised volume size must come from this volume,
                # including sizes different from the usual desktop fixture.
                volume_size += 2048
                disk.write(bytes(2048))
                disk.seek(len(header) + 0x30)
                disk.write(struct.pack(">Q", volume_size // 2048))
        output = run(work, "-bfsget", media, "vol:0/" + kernel, "actual")
        assert f"at byte {len(header)} of the disk" in output, output
        assert (work / "actual").read_bytes() == expected
        if volumes == 2:
            output = run(work, "-bfsls", media, "vol:1/" + kernel)
            assert f"at byte {second * 512} of the disk" in output, output
            assert f"file of {len(expected)} bytes" in output, output
        run(work, "-bfsls", media, f"vol:{volumes}/" + kernel, success=False)
        output = run(work, "-headless", "-nosound", "-scsi0", media, "-seconds", "0",
                     "-dumpram", "initial.ram")
        assert "hle: kernel at 00055278" in output, output
        shown_offset = 0 if media == "embedded.iso" else len(header)
        if media == "embedded.iso":
            assert "CD volume 'BeOS R4.5.2 PPC' at 0 MB, shown from there" in output, output
            assert f"CD-ROM, {volume_size // 2048} blocks of 2048 bytes" in output, output
        if media == "apple.iso":
            assert f"CD-ROM, {(size + len(header)) // 2048} blocks of 2048 bytes" in output, output
        ram = (work / "initial.ram").read_bytes()
        pointer = struct.unpack_from(">I", ram, 0x301c)[0]
        extent = {}
        for _ in range(32):
            next_node, name, length, data = struct.unpack_from(">4I", ram, pointer)
            key = ram[name:ram.index(b"\0", name)]
            if key in (b"boot_kernel_off", b"boot_kernel_size"):
                assert length == 8
                extent[key] = struct.unpack_from(">Q", ram, data)[0]
            if key == b"boot_kernel_partition_id":
                assert length == 4
                extent[key] = struct.unpack_from(">I", ram, data)[0]
            if not next_node:
                break
            pointer = next_node
        assert extent == {b"boot_kernel_off": shown_offset, b"boot_kernel_size": volume_size,
                          b"boot_kernel_partition_id": int(media == "apple.iso")}, extent

    run(work, "-headless", "-nosound", "-scsi3", "embedded.iso", "-seconds", "0", "-suspend")
    output = run(work, "-headless", "-nosound", "-scsi3", "embedded.iso",
                 "-seconds", "0", "-resume", "bebox.sav")
    assert "state: resumed native checkpoint" in output, output

    # An indexed raw track presents the same 2048-byte data sectors as the ISO.
    sync = b"\x00" + b"\xff" * 10 + b"\x00"
    raw_header = sync + b"\x00\x02\x00\x01"
    with (work / "apple.iso").open("rb") as iso, (work / "raw.bin").open("wb") as raw:
        raw.write((raw_header + bytes(2336)) * 2)
        while sector := iso.read(2048):
            raw.write(raw_header + sector + bytes(288))
    (work / "raw.cue").write_text(
        'FILE "raw.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:02\n')
    output = run(work, "-bfsget", "raw.cue", kernel, "raw-kernel")
    assert "at byte 32768 of the disk" in output, output
    assert (work / "raw-kernel").read_bytes() == expected
    output = run(work, "-cdscan", "raw.cue")
    assert "BFS superblock at sector 64 (big endian, PowerPC)" in output, output
    assert "to boot it: -cdide <image> -cdoffset 64" in output, output
    assert "bootrom search: 526 PEF containers, 0 boot ROM images" in output, output
    output = run(work, "-cdscan", "raw.bin")
    assert "2352 byte sectors, data at +16)" in output, output
    assert "BFS superblock at sector 72 (big endian, PowerPC)" in output, output
    output = run(work, "-headless", "-nosound", "-cdide", "raw.bin", "-cdoffset", "72",
                 "-seconds", "0", "-dumpram", "cdide-bin.ram")
    assert "573984 sectors from sector 72" in output, output
    assert "hle: kernel at 00055278" in output, output
    output = run(work, "-headless", "-nosound", "-scsi0", "raw.cue", "-seconds", "1")
    assert "hle: booting from volume 'BeOS R4.5.2 PPC' (CD)" in output, output
    assert "bebox: ran " in output, output

    output = run(work, "-headless", "-nosound", "-cdide", "raw.cue",
                 "-cdoffset", "64", "-seconds", "1", "-suspend")
    assert "573984 sectors from sector 64" in output, output
    output = run(work, "-headless", "-nosound", "-cdide", "raw.cue",
                 "-cdoffset", "64", "-seconds", "0", "-resume", "bebox.sav")
    assert "state: resumed native checkpoint" in output, output
    run(work, "-headless", "-nosound", "-cdide", "raw.cue", "-cdoffset", "63",
        "-seconds", "0", "-resume", "bebox.sav", success=False)

    # Two contiguous data tracks in different files, with the bootable volume
    # beyond the first backing file. The first track and the second track's
    # prefix are both part of the cooked 512-byte sector address space.
    (work / "prefix.bin").write_bytes(bytes(2 * 2048))
    (work / "split.cue").write_text(
        'FILE "prefix.bin" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n'
        'FILE "embedded.iso" BINARY\n  TRACK 02 MODE1/2048\n    INDEX 01 00:00:00\n')
    output = run(work, "-bfsget", "split.cue", kernel, "split-kernel")
    assert "at byte 36864 of the disk" in output, output
    assert (work / "split-kernel").read_bytes() == expected

    for options in (("-scsi3", "split.cue"),
                    ("-cdide", "split.cue", "-cdoffset", "72")):
        output = run(work, "-headless", "-nosound", *options, "-seconds", "1", "-suspend")
        assert "hle: booting from volume 'BeOS R4.5.2 PPC' (CD)" in output, output
        output = run(work, "-headless", "-nosound", *options,
                     "-seconds", "0", "-resume", "bebox.sav")
        assert "state: resumed native checkpoint" in output, output

    output = run(work, "-headless", "-nosound", "-scsi0", "apple.iso",
                 "-hd0", "partitioned.img", "-seconds", "0")
    assert "hle: booting from volume 'BeOS R4.5.2 PPC'\n" in output, output

    (work / "bebox.cfg").write_text(
        'cdide = "raw.cue"\ncdoffset = 64\nshare = shared\nsharefree = 16\n'
        'headless = yes\nnosound = yes\nseconds = 0\n')
    (work / "shared").mkdir()
    configured = subprocess.run([BINARY, "-local"], cwd=work, capture_output=True,
                                text=True, timeout=90)
    output = configured.stdout + configured.stderr
    assert configured.returncode == 0, output
    assert "573984 sectors from sector 64" in output, output
    assert "hle: kernel at 00055278" in output, output
    assert "32768 clusters of 512 bytes (0 used), 16 MB" in output, output

    # Exposing the preceding sector as IDE sector zero hides the BFS volume.
    overridden = subprocess.run([BINARY, "-cdoffset", "63"], cwd=work,
                                capture_output=True, text=True, timeout=90)
    output = overridden.stdout + overridden.stderr
    assert overridden.returncode != 0, output
    assert "hle: no BeOS volume with beos/system/kernel_joe on the disks" in output, output
