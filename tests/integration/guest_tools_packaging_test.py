"""Check optional Guest Tools packaging without third-party driver files."""

import hashlib
import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile


def test_stage(cmake, root, work):
    resource = work / "share" / "blink603" / "guest-tools"
    script = root / "cmake" / "StageGuestTools.cmake"
    source = work / "local.iso"
    block = 2048
    image = bytearray(19 * block)
    primary = memoryview(image)[16 * block:17 * block]
    primary[:7] = b"\x01CD001\x01"
    primary[40:72] = b"BLINK603_TOOLS".ljust(32, b"\0")
    primary[80] = primary[87] = 19
    primary[129] = primary[130] = 8
    primary[156] = 34
    primary[158] = primary[165] = 18
    primary[167] = primary[172] = 8
    primary[181] = 2
    image[17 * block:17 * block + 7] = b"\xffCD001\x01"
    source.write_bytes(image)
    notices = work / "notices.txt"
    notices.write_text("Synthetic test image.\n")
    digest = hashlib.sha256(image).hexdigest()

    def stage(*options):
        return subprocess.run(
            [cmake, f"-DBLINK603_GUEST_TOOLS_DEST={resource}", *options, "-P", str(script)],
            capture_output=True, text=True, timeout=15)

    args = (f"-DBLINK603_GUEST_TOOLS_ISO={source}", "-DBLINK603_GUEST_TOOLS_VERSION=1.2.3",
            f"-DBLINK603_GUEST_TOOLS_NOTICES={notices}")
    good = stage(*args, f"-DBLINK603_GUEST_TOOLS_SHA256={digest}")
    assert good.returncode == 0, good.stderr
    assert (resource / "Blink603-Guest-Tools.iso").read_bytes() == image
    assert (resource / "manifest.txt").read_text() == f"version=1.2.3\nsha256={digest}\n"
    assert (resource / "NOTICE.txt").read_bytes() == notices.read_bytes()
    bad = stage(*args, f"-DBLINK603_GUEST_TOOLS_SHA256={'0' * 64}")
    assert bad.returncode != 0 and "SHA-256" in bad.stderr, bad.stderr
    assert (resource / "Blink603-Guest-Tools.iso").read_bytes() == image
    primary[574:702] = b"BLINK603_TOOLS 1.0.0".ljust(128, b" ")
    source.write_bytes(image)
    mismatch = stage(*args)
    assert mismatch.returncode != 0 and "version embedded in the ISO" in mismatch.stderr
    omitted = stage()
    assert omitted.returncode == 0, omitted.stderr
    assert not resource.exists()


def test_linux_bundle(cmake, root, work):
    source = work / "local.iso"
    notices = work / "notices.txt"
    binary = work / "blink603"
    binary.write_text("#!/bin/sh\nexit 0\n")
    binary.chmod(0o755)
    version = work / "blink603-version.txt"
    version.write_text("0.1.0+source\n")
    output = work / "packages"
    name = "Blink603-0.1.0+source-linux-x86_64"
    archive = output / f"{name}.tar.gz"

    def build(*options):
        return subprocess.run([
            cmake, f"-DBLINK_BINARY={binary}", f"-DBLINK603_VERSION_FILE={version}",
            f"-DBLINK_LINUX_OUTPUT={output}", "-DBLINK_LINUX_ARCH=x86_64",
            *options, "-P", str(root / "packaging/linux/Bundle.cmake"),
        ], capture_output=True, text=True, timeout=15)

    missing = build()
    assert missing.returncode != 0 and "Guest Tools ISO" in missing.stderr, missing.stderr
    assert not archive.exists()
    digest = hashlib.sha256(source.read_bytes()).hexdigest()
    args = (f"-DBLINK603_GUEST_TOOLS_ISO={source}", "-DBLINK603_GUEST_TOOLS_VERSION=1.0.0",
            f"-DBLINK603_GUEST_TOOLS_NOTICES={notices}")
    invalid = build(*args, f"-DBLINK603_GUEST_TOOLS_SHA256={'0' * 64}")
    assert invalid.returncode != 0 and "SHA-256" in invalid.stderr, invalid.stderr
    assert not archive.exists()
    unpinned = build(*args)
    assert unpinned.returncode != 0 and "SHA-256" in unpinned.stderr, unpinned.stderr
    assert not archive.exists()

    result = build(*args, f"-DBLINK603_GUEST_TOOLS_SHA256={digest}")
    assert result.returncode == 0, result.stderr
    expected = {
        "bin/blink603": binary.read_bytes(),
        "share/blink603/guest-tools/Blink603-Guest-Tools.iso": source.read_bytes(),
        "share/blink603/guest-tools/manifest.txt": f"version=1.0.0\nsha256={digest}\n".encode(),
        "share/blink603/guest-tools/NOTICE.txt": notices.read_bytes(),
        "share/icons/hicolor/scalable/apps/blink603.svg": (root / "assets/icons/Blink603.svg").read_bytes(),
        "share/doc/blink603/LICENSE": (root / "LICENSE").read_bytes(),
        "share/doc/blink603/BeBox-MIT.txt": (root / "src/hobbit/vendor/LICENSE").read_bytes(),
        "share/doc/blink603/Atkinson-Hyperlegible-OFL.txt":
            (root / "assets/fonts/Atkinson-Hyperlegible-OFL.txt").read_bytes(),
    }
    with tarfile.open(archive, "r:gz") as package:
        for path, contents in expected.items():
            assert package.extractfile(f"{name}/{path}").read() == contents, path
        assert package.getmember(f"{name}/bin/blink603").mode & 0o111 == 0o111
        desktop = package.extractfile(f"{name}/share/applications/blink603.desktop").read()
        assert b"Exec=blink603\n" in desktop and b"Icon=blink603\n" in desktop
        for path in ("README.txt", "share/doc/blink603/THIRD-PARTY-NOTICES.md",
                     "share/doc/blink603/ACKNOWLEDGEMENTS.md"):
            assert package.getmember(f"{name}/{path}").size > 0


def test_bbvideo_only(cli, work):
    result = subprocess.run([sys.executable, str(cli), "--help"], capture_output=True,
                            text=True, timeout=15)
    assert "--bbvideo-only" in result.stdout
    assert "--setup-binary" in result.stdout
    assert "--diagnostics-binary" in result.stdout
    assert "--r3-voodoo-binary" in result.stdout
    result = subprocess.run([sys.executable, str(cli), str(work / "missing.iso"),
                             str(work / "output.iso"), "--bbvideo-only", "--cirrus", "patch.sh"],
                            capture_output=True, text=True, timeout=15)
    assert result.returncode != 0 and "--cirrus" in result.stderr, result.stderr
    result = subprocess.run([sys.executable, str(cli), str(work / "missing.iso"),
                             str(work / "output.iso"), "--bbvideo-only", "--r3-voodoo-binary", "thdfx"],
                            capture_output=True, text=True, timeout=15)
    assert result.returncode != 0 and "full Guest Tools disc" in result.stderr, result.stderr


def test_guest_app_payload(cli, work):
    spec = importlib.util.spec_from_file_location("build_guest_cd", cli)
    builder = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(builder)

    media = work / "apps"
    media.mkdir()
    binary = work / "Diagnostics"
    signature = b"application/x-vnd.Blink603-Diagnostics"
    builder.add_guest_app(media, "diagnostics", "DIAGNOSE", None, signature)
    assert (media / "SOURCE" / "DIAGNOSE" / "DIAGNOSE.CPP").is_file()
    assert (media / "SOURCE" / "DIAGNOSE" / "DIAGNOSE.MAK").is_file()
    assert {entry.name for entry in media.iterdir()} == {"SOURCE"}
    assert not (media / "DIAGNOSE").exists()

    current = b"Joy!peffpwpc" + signature + builder.DISC_ID + b"\x01"
    binary.write_bytes(current)
    builder.add_guest_app(media, "diagnostics", "DIAGNOSE", binary, signature)
    installed = media / "DIAGNOSE"
    assert {entry.name for entry in media.iterdir()} == {"SOURCE", "DIAGNOSE"}
    assert installed.read_bytes() == binary.read_bytes()
    assert installed.stat().st_mode & 0o111 == 0o111

    for invalid in (b"Joy!peffpwpc" + signature, b"Joy!peffm68k" + signature + builder.DISC_ID + b"\0",
                    current.replace(builder.DISC_ID, b"BLINK603_TOOLS 0.1.0"),
                    current.replace(builder.DISC_ID, builder.DISC_ID + b"0")):
        binary.write_bytes(invalid)
        try:
            builder.add_guest_app(media, "diagnostics", "DIAGNOSE", binary, signature)
        except ValueError:
            pass
        else:
            raise AssertionError("Accepted an incompatible guest application")
    assert installed.read_bytes() == current


def test_bridge_install(root, work):
    disc = work / "bridge disc"
    script = disc / "SCRIPTS" / "INSTALL.SH"
    script.parent.mkdir(parents=True)
    config = work / "bridge-config"
    startup = config / "boot" / "UserBootscript"
    startup.parent.mkdir(parents=True)
    startup.write_bytes(b"# user commands\necho existing\n")
    finish = startup.with_name("UserShutdownFinishScript")
    finish.write_bytes(b"#!/bin/sh\n# user shutdown commands\nexit 0\n")
    finish.chmod(0o750)
    bridge = disc / "SERVICES" / "BRIDGE;1"
    bridge.parent.mkdir()
    bridge.write_text("""#!/bin/sh
case "$1" in
    --running) exit 1 ;;
    --ready) exit 1 ;;
    --shutdown-finish) touch "$BLINK603_TEST_FINISHED" ;;
esac
""")
    installer = (root / "tools" / "guest" / "install.sh").read_text()
    script.write_text(installer.replace("config=/boot/home/config", 'config="$BLINK603_TEST_GUEST_CONFIG"')
                      .replace("$(uname -srm)", "BeOS ${TEST_RELEASE:-4.5} BeBox")
                      .replace("/boot/home/config/blink603-tools/Bridge",
                               str(config / "blink603-tools" / "Bridge")))
    finished = work / "reported-finish"
    env = dict(os.environ, BLINK603_TEST_GUEST_CONFIG=str(config), BLINK603_TEST_FINISHED=str(finished))

    def run(*args, **extra_env):
        return subprocess.run(["sh", str(script), "bridge", *args],
                              capture_output=True, text=True, timeout=10, env=dict(env, **extra_env))

    for release in ("1", "4.0"):
        assert run("--status", TEST_RELEASE=release).stdout.strip() == "unavailable"
        assert run("--install", TEST_RELEASE=release).returncode != 0
    assert run("--status").stdout.strip() == "missing"
    assert run("--install").returncode == 0
    installed = config / "blink603-tools" / "Bridge"
    assert installed.read_bytes() == bridge.read_bytes()
    assert run("--status", TEST_RELEASE="1").stdout.strip() == "remove-only"
    assert run("--remove", TEST_RELEASE="1").returncode == 0
    assert not installed.exists()
    assert run("--install").returncode == 0
    assert installed.stat().st_mode & 0o111
    assert startup.read_bytes().startswith(b"# user commands\necho existing\n")
    assert run("--enable-autostart").returncode == 0
    assert run("--enable-autostart").returncode == 0
    assert startup.read_text().count("# BEGIN Blink603 Clipboard Service") == 1
    assert run("--status").stdout.strip() == "autostart"
    failed_start = run("--start")
    assert failed_start.returncode != 0 and "did not start" in failed_start.stderr
    assert run("--status").stdout.strip() == "autostart"
    assert run("--disable-autostart").returncode == 0
    assert run("--status").stdout.strip() == "installed"
    assert startup.read_bytes() == b"# user commands\necho existing\n"
    assert finish.stat().st_mode & 0o777 == 0o750
    assert finish.read_bytes().startswith(b"#!/bin/sh\n")
    assert finish.read_text().count("--shutdown-finish") == 1
    subprocess.run(["sh", str(finish)], check=True, timeout=5, env=env)
    assert finished.is_file()

    # Failing to publish the final script restores the exact earlier files.
    wrappers = work / "bridge-wrappers"
    wrappers.mkdir()
    move = wrappers / "mv"
    move.write_text("""#!/bin/sh
for last; do :; done
case "$*:$last" in
    */staged/*:*/UserBootscript) exit 71 ;;
esac
exec /bin/mv "$@"
""")
    move.chmod(0o755)
    originals = tuple(path.read_bytes() for path in (installed, finish, startup))
    bridge.write_bytes(b"replacement daemon")
    assert run("--autostart", PATH=str(wrappers) + os.pathsep + env["PATH"]).returncode != 0
    assert tuple(path.read_bytes() for path in (installed, finish, startup)) == originals
    assert finish.stat().st_mode & 0o777 == 0o750
    bridge.write_bytes(originals[0])
    saved_finish = finish.read_bytes()
    finish.write_bytes(saved_finish + b"# BEGIN Blink603 Guest Daemon shutdown\n")
    status = subprocess.run(["sh", str(script), "bridge", "--manual"],
                            capture_output=True, timeout=10, env=env)
    assert status.returncode != 0
    assert finish.read_bytes() == saved_finish + b"# BEGIN Blink603 Guest Daemon shutdown\n"
    finish.write_bytes(saved_finish)
    assert run("--remove").returncode == 0
    assert not installed.exists()
    assert finish.read_bytes() == b"#!/bin/sh\n# user shutdown commands\nexit 0\n"


def test_bbvideo_install(root, work):
    config = work / "guest config"
    disc = work / "Guest Tools"
    script = disc / "SCRIPTS" / "INSTALL.SH"
    script.parent.mkdir(parents=True)
    installed = config / "add-ons" / "app_server" / "bbvideo"
    installer = (root / "tools" / "guest" / "install.sh").read_text()
    # Redirect the guest path and exercise the prebuilt add-on route on the host.
    script.write_text(installer.replace("config=/boot/home/config", 'config="$BLINK603_TEST_GUEST_CONFIG"')
                      .replace("[ -f /boot/develop/etc/makefile-engine ]", "false")
                      .replace("$(uname -srm)", "BeOS 4.5 BeBox"))
    binary = disc / "DRIVERS" / "BBVIDEO" / "BBVIDEO.BIN;1"
    binary.parent.mkdir(parents=True)
    binary.write_bytes(b"initial add-on")

    def run(*arguments):
        env = dict(os.environ, BLINK603_TEST_GUEST_CONFIG=str(config))
        return subprocess.run(["sh", str(script), *arguments], capture_output=True,
                              text=True, env=env, timeout=15)

    assert run("bbvideo", "--status").stdout == "missing\n"
    initial = run("bbvideo")
    assert initial.returncode == 0, initial.stderr
    assert installed.read_bytes() == b"initial add-on"
    assert run("bbvideo", "--status").stdout == "installed\n"
    binary.write_bytes(b"updated add-on")
    updated = run("bbvideo", "--upgrade")
    assert updated.returncode == 0, updated.stderr
    assert installed.read_bytes() == b"updated add-on"
    backup = config / "blink603-tools" / "bbvideo.previous"
    assert backup.read_bytes() == b"initial add-on"
    assert run("bbvideo", "--upgrade").returncode == 0
    assert backup.read_bytes() == b"initial add-on"
    assert run("bbvideo", "--status").stdout == "rollback\n"
    rolled_back = run("bbvideo", "--rollback")
    assert rolled_back.returncode == 0, rolled_back.stderr
    assert installed.read_bytes() == b"initial add-on"
    assert run("bbvideo", "--rollback").returncode != 0
    assert installed.read_bytes() == b"initial add-on"

    # Guest installations before the graphical installer have a PID-suffixed backup.
    backup.with_name("bbvideo.previous-12").write_bytes(b"legacy add-on")
    restored = run("bbvideo", "--rollback")
    assert restored.returncode == 0, restored.stderr
    assert installed.read_bytes() == b"legacy add-on"

    installed.unlink()
    assert run("bbvideo", "--rollback").returncode != 0
    assert not installed.exists()
    # A missing update payload and an occupied lock preserve the installed driver.
    binary.unlink()
    assert run("bbvideo").returncode != 0
    assert not installed.exists()
    binary.write_bytes(b"replacement add-on")
    assert run("bbvideo").returncode == 0
    assert run("bbvideo", "--remove").returncode == 0
    assert not installed.exists()
    assert run("bbvideo").returncode == 0
    binary.unlink()
    assert run("bbvideo", "--upgrade").returncode != 0
    assert installed.read_bytes() == b"replacement add-on"
    lock = config / "blink603-tools" / ".install"
    lock.mkdir()
    assert run("bbvideo", "--upgrade").returncode != 0
    assert lock.is_dir() and installed.read_bytes() == b"replacement add-on"
    installed.unlink()
    installed.symlink_to(binary)
    assert run("bbvideo", "--status").stdout == "blocked\n"
    missing = run("voodoo")
    assert missing.returncode != 0 and "does not contain the Voodoo tools" in missing.stderr

    # Setup uses the disc payload to decide whether to offer Voodoo.
    assert run("voodoo", "--status").stdout == "unavailable\n"
    archive = disc / "DRIVERS" / "VOODOO" / "TOOLS.TGZ;1"
    archive.parent.mkdir()
    archive.touch()
    available = run("voodoo", "--status")
    assert available.returncode == 0 and available.stdout == "available\n"


def test_voodoo_install(root, work):
    disc = work / "voodoo-disc"
    script = disc / "SCRIPTS" / "INSTALL.SH"
    script.parent.mkdir(parents=True)
    config = work / "voodoo-config"
    installer = (root / "tools" / "guest" / "install.sh").read_text()
    script.write_text(installer.replace("config=/boot/home/config", 'config="$BLINK603_TEST_GUEST_CONFIG"')
                      .replace("$(uname -srm)", "BeOS ${TEST_RELEASE:-4.5} BeBox")
                      .replace("/boot/beos/system", '"$BLINK603_TEST_GUEST_CONFIG/system"'))
    source = work / "voodoo-payload"
    for name in ("LICENSE-3DFX.txt", "opengl/COPYRIGHT-Mesa.txt", "driver/thdfx",
                 "lib/voodoo1/lib3DfxGlide2X.so",
                 "opengl/lib/libMesaGL.so", "opengl/lib/libMesaGLU.so", "opengl/lib/libGL.so",
                 "tests/voodoo1/glidereset", "opengl/voodoo", "opengl/demos/unused"):
        entry = source / name
        entry.parent.mkdir(parents=True, exist_ok=True)
        entry.write_text(name)
    archive = disc / "DRIVERS" / "VOODOO" / "TOOLS.TGZ"
    archive.parent.mkdir(parents=True)
    with tarfile.open(archive, "w:gz") as payload:
        payload.add(source, arcname="bebox-tools/3dfx-beos-ppc-1.0")

    result = subprocess.run(["sh", str(script), "voodoo"], capture_output=True,
                            text=True, timeout=15,
                            env=dict(os.environ, BLINK603_TEST_GUEST_CONFIG=str(config)))
    assert result.returncode == 0, result.stderr
    driver = config / "add-ons" / "kernel" / "drivers"
    assert (driver / "bin" / "thdfx").read_text() == "driver/thdfx"
    assert (driver / "dev" / "thdfx").read_text() == "driver/thdfx"
    assert (config / "lib" / "voodoo" / "libGL.so").read_text() == "opengl/lib/libGL.so"
    installed = config / "blink603-tools" / "voodoo"
    assert (installed / "LICENSE-3DFX.txt").is_file()
    assert (installed / "opengl" / "COPYRIGHT-Mesa.txt").is_file()
    assert not (installed / "opengl" / "demos").exists()
    args = ["sh", str(script), "voodoo"]
    env = dict(os.environ, BLINK603_TEST_GUEST_CONFIG=str(config))
    assert subprocess.run(args + ["--status"], capture_output=True, text=True,
                          timeout=15, env=env).stdout == "installed\n"
    archive.unlink()
    assert subprocess.run(args + ["--status"], capture_output=True, text=True,
                          timeout=15, env=env).stdout == "installed\n"
    changed = config / "lib" / "libMesaGL.so"
    original = changed.read_bytes()
    changed.write_bytes(b"user replacement")
    assert subprocess.run(args + ["--remove"], capture_output=True, timeout=15, env=env).returncode != 0
    assert (driver / "bin" / "thdfx").is_file()
    changed.write_bytes(original)
    assert subprocess.run(args + ["--remove"], capture_output=True, timeout=15, env=env).returncode == 0
    assert not installed.exists() and not (driver / "dev" / "thdfx").is_symlink()
    assert not changed.exists()

    with tarfile.open(archive, "w:gz") as payload:
        payload.add(source, arcname="bebox-tools/3dfx-beos-ppc-1.0")
    assert subprocess.run(args, capture_output=True, timeout=15, env=env).returncode == 0
    # Older installers moved the binaries out of the managed directory.
    (installed / "driver" / "thdfx").unlink()
    assert subprocess.run(args + ["--upgrade"], capture_output=True, timeout=15, env=env).returncode == 0
    assert subprocess.run(args + ["--rollback"], capture_output=True, timeout=15, env=env).returncode == 0
    (installed / "driver" / "thdfx").unlink()
    result = subprocess.run(args + ["--remove"], capture_output=True, timeout=15, env=env)
    assert result.returncode == 0, result.stderr
    assert not installed.exists() and not (driver / "bin" / "thdfx").exists()

    def run(*options, release="1"):
        return subprocess.run([*args, *options], capture_output=True, text=True, timeout=15,
                              env=dict(env, TEST_RELEASE=release))

    assert run("--status", release="4.0").stdout == "available\n"
    assert run("--status", release="5.0").stdout == "available\n"
    assert run("--status", release="2").stdout == "unavailable\n"
    system = config / "system"
    system.mkdir()
    kernel = system / "kernel_joe"
    kernel.write_bytes(b"PR2\x00some unrelated R3 bytes")
    assert run().returncode != 0
    kernel.write_bytes(b"R3\xc2\xa91991-1998 Be Incorporated")
    (disc / "VERSION.TXT").write_text("1.2.0\n")
    assert run("--status").stdout == "unavailable\n"
    binary = archive.parent / "R3/THDFX;1"
    binary.parent.mkdir()
    binary.write_bytes(b"r3 driver")
    assert run("--status").stdout == "available-r3\n"
    target = system / "add-ons/kernel/drivers/thdfx"
    target.parent.mkdir(parents=True)
    target.write_bytes(b"unmanaged")
    assert run().returncode != 0 and target.read_bytes() == b"unmanaged"
    target.unlink()
    assert run().returncode == 0
    assert target.read_bytes() == b"r3 driver" and not (driver / "dev/thdfx").is_symlink()
    assert run().returncode != 0
    assert run("--rollback").returncode != 0
    binary.write_bytes(b"new driver")
    assert run("--upgrade").returncode == 0
    assert target.read_bytes() == b"new driver"
    assert "already installed" in run("--upgrade").stdout
    target.write_bytes(b"replaced")
    assert run("--rollback").returncode != 0 and run("--remove").returncode != 0
    assert target.read_bytes() == b"replaced"
    target.write_bytes(b"new driver")
    # Failure after replacing the driver must restore the current files and backup.
    saved_mesa = installed.with_name("voodoo.previous") / "opengl/lib/libMesaGL.so"
    mesa_bytes = saved_mesa.read_bytes()
    saved_mesa.unlink()
    assert run("--rollback").returncode != 0
    assert target.read_bytes() == b"new driver" and changed.read_bytes() == original
    assert (installed / "driver/thdfx").read_bytes() == b"new driver"
    saved_mesa.write_bytes(mesa_bytes)
    assert run("--rollback").returncode == 0
    assert target.read_bytes() == b"r3 driver"
    archive.unlink()
    assert run("--remove").returncode == 0
    assert not target.exists() and not installed.exists()


if __name__ == "__main__":
    cmake, source = sys.argv[1:]
    root = Path(source)
    with tempfile.TemporaryDirectory(prefix="blink603-tools-package-") as temp:
        work = Path(temp)
        test_stage(cmake, root, work)
        test_linux_bundle(cmake, root, work)
        cli = root / "tools" / "guest" / "build_cd.py"
        test_bbvideo_only(cli, work)
        test_guest_app_payload(cli, work)
        test_bbvideo_install(root, work)
        test_voodoo_install(root, work)
        test_bridge_install(root, work)
