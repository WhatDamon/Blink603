#!/usr/bin/env python3
"""Build a Blink603 guest tools CD from a locally downloaded BeBox Tools ISO."""

import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile


UPSTREAM_SIZE = 3_053_568
UPSTREAM_SHA256 = "b9f8bafd00d860fcb9ee2be8453503cf3e614c9691e1a8dda82e7f50d67c4e8a"
VOLUME = "BLINK603_TOOLS"
HERE = Path(__file__).resolve().parent
BBVIDEO_COLOR_FIX = b"BeOS Preview Release display modes enabled"
LINK_HEADER = HERE.parent.parent / "src" / "guest_link.h"
TOOLS_VERSION = re.search(rb'^#define BLINK603_GUEST_TOOLS_VERSION "([A-Za-z0-9][A-Za-z0-9._+-]{0,62})"$',
                          LINK_HEADER.read_bytes(), re.M)[1]
DISC_ID = b"BLINK603_TOOLS " + TOOLS_VERSION


def add_bbvideo_sources(payload, media, work):
    source = work / "bbvideo"
    destination = media / "SOURCE" / "BBVIDEO"
    destination.mkdir(parents=True)
    source.mkdir()
    files = {"bbvideo.c": "BBVIDEO.C", "Makefile": "BBVIDEO.MAK"}
    with tarfile.open(payload, "r:gz") as archive:
        for name in files:
            with archive.extractfile(f"bebox-tools/bbvideo/{name}") as driver, (source / name).open("wb") as output:
                shutil.copyfileobj(driver, output)
    with (HERE / "bbvideo-preview-color.patch").open("rb") as patch:
        subprocess.run(["patch", "-p1"], cwd=source, stdin=patch, check=True, timeout=30)
    for name, disc_name in files.items():
        shutil.copyfile(source / name, destination / disc_name)


def add_guest_app(media, source_name, disc_name, binary, *required_strings, subdir=None):
    destination = media / "SOURCE" / disc_name
    destination.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(HERE / f"{source_name}.cpp", destination / f"{disc_name}.CPP")
    shutil.copyfile(HERE / f"{source_name}.mk", destination / f"{disc_name}.MAK")
    shutil.copyfile(LINK_HEADER, destination / "LINK.H")
    if binary is None:
        return
    program = binary.read_bytes()
    # PEF pattern-initialized data can encode a string's trailing NUL separately.
    if (not program.startswith(b"Joy!peffpwpc") or
            not re.search(re.escape(DISC_ID) + rb"(?![A-Za-z0-9._+-])", program) or
            any(value not in program for value in required_strings)):
        raise ValueError(f"Expected a BeOS PowerPC {disc_name} application built for Guest Tools {TOOLS_VERSION.decode()}.")
    path = (media / subdir if subdir else media) / disc_name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(program)
    path.chmod(0o755)


def build_cd(source, output, cirrus, bbvideo_binary=None, *,
             bbvideo_only=False, setup_binary=None, diagnostics_binary=None, bridge_binary=None,
             r3_voodoo_binary=None):
    if bbvideo_only and r3_voodoo_binary:
        raise ValueError("The R3 Voodoo driver requires the full Guest Tools disc.")
    if output.exists():
        raise ValueError(f"Output already exists: {output}")
    with source.open("rb") as stream:
        source_bytes = stream.read(UPSTREAM_SIZE + 1)
    if (len(source_bytes) != UPSTREAM_SIZE or
            hashlib.sha256(source_bytes).hexdigest() != UPSTREAM_SHA256):
        raise ValueError("Expected the BeBox Tools ISO linked from the upstream download page.")

    with tempfile.TemporaryDirectory(prefix=".blink603-tools-", dir=output.parent) as temp:
        root = Path(temp)
        media = root / "files"
        media.mkdir()
        original = root / "upstream.iso"
        original.write_bytes(source_bytes)
        drivers = media / "DRIVERS"
        payload_path = root / "upstream-tools.tgz" if bbvideo_only else drivers / "VOODOO" / "TOOLS.TGZ"
        payload_path.parent.mkdir(parents=True, exist_ok=True)
        with payload_path.open("wb") as payload:
            subprocess.run(["bsdtar", "-xOf", original, "tools.tgz"], stdout=payload,
                           check=True, timeout=30)
        add_bbvideo_sources(payload_path, media, root)
        if not bbvideo_only:
            sources = media / "SOURCE" / "VOODOO" / "R3"
            sources.mkdir(parents=True)
            shutil.copyfile(HERE / "r3/thdfx.c", sources / "THDFX.C")
            if r3_voodoo_binary:
                driver = r3_voodoo_binary.read_bytes()
                symbols = (b"3dfx_0", b"R3 Voodoo", b"get_nth_pci_info", b"init_driver")
                if not driver.startswith(b"Joy!peffpwpc") or not all(s in driver for s in symbols):
                    raise ValueError("Expected the Blink603 R3 PowerPC thdfx driver.")
                target = drivers / "VOODOO" / "R3" / "THDFX"
                target.parent.mkdir()
                target.write_bytes(driver)
        scripts = media / "SCRIPTS"
        scripts.mkdir()
        shutil.copyfile(HERE / "install.sh", scripts / "INSTALL.SH")
        shutil.copyfile(HERE / "README.txt", media / "README.TXT")
        (media / "VERSION.TXT").write_bytes(TOOLS_VERSION + b"\n")
        add_guest_app(media, "setup", "SETUP", setup_binary,
                      b"application/x-vnd.Blink603-Setup", b"SCRIPTS/INSTALL.SH")
        add_guest_app(media, "diagnostics", "DIAGNOSE", diagnostics_binary, b"application/x-vnd.Blink603-Diagnostics")
        add_guest_app(media, "bridge", "BRIDGE", bridge_binary,
                      b"application/x-vnd.Blink603-Bridge", subdir="SERVICES")
        bridge_source = media / "SOURCE" / "BRIDGE"
        shutil.copyfile(HERE.parent.parent / "src" / "guest_link.c", bridge_source / "LINK.CPP")
        if cirrus:
            destination = drivers / "CIRRUS"
            destination.mkdir(parents=True)
            shutil.copyfile(cirrus, destination / "CIRRUS.SH")
        if bbvideo_binary:
            driver = bbvideo_binary.read_bytes()
            if not driver.startswith(b"Joy!peffpwpc"):
                raise ValueError("The bbvideo add-on must be a BeOS PowerPC PEF file.")
            if BBVIDEO_COLOR_FIX not in driver:
                raise ValueError("Build the bbvideo add-on from the updated Guest Tools sources first.")
            destination = drivers / "BBVIDEO"
            destination.mkdir(parents=True)
            (destination / "BBVIDEO.BIN").write_bytes(driver)

        image = root / "tools.iso"
        if sys.platform == "darwin":
            command = ["hdiutil", "makehybrid", "-iso", "-iso-volume-name", VOLUME,
                       "-application", DISC_ID.decode(), "-o", image, media]
        else:
            command = ["xorriso", "-as", "mkisofs", "-R", "-V", VOLUME,
                       "-A", DISC_ID.decode(), "-o", image, media]
        subprocess.run(command, check=True, timeout=60)
        # Publish the complete image without replacing an image created by another process.
        os.link(image, output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="upstream bebox-tools.iso")
    parser.add_argument("output", type=Path, help="path for the new ISO")
    parser.add_argument("--cirrus", type=Path, help="optional local cirrus4mb.sh")
    parser.add_argument("--bbvideo-binary", type=Path, help="optional bbvideo add-on built on BeOS R4.5.2")
    parser.add_argument("--setup-binary", type=Path, help="optional Setup application built on BeOS PowerPC")
    parser.add_argument("--diagnostics-binary", type=Path, help="optional Diagnostics application built on BeOS PowerPC")
    parser.add_argument("--bridge-binary", type=Path, help="optional Guest Daemon built on BeOS PowerPC")
    parser.add_argument("--r3-voodoo-binary", type=Path, help="thdfx built on BeOS R3 PowerPC")
    parser.add_argument("--bbvideo-only", action="store_true", help="build a CD containing only bbvideo tools")
    args = parser.parse_args()
    if args.bbvideo_only and args.cirrus:
        parser.error("--cirrus cannot be used with --bbvideo-only")
    try:
        build_cd(args.source.resolve(), args.output.absolute(), args.cirrus, args.bbvideo_binary,
                 bbvideo_only=args.bbvideo_only, setup_binary=args.setup_binary,
                 diagnostics_binary=args.diagnostics_binary, bridge_binary=args.bridge_binary,
                 r3_voodoo_binary=args.r3_voodoo_binary)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
