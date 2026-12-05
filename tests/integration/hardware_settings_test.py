#!/usr/bin/env python3
"""Drive the SDL settings and the no-ROM reboot path on an isolated X11 display."""

from contextlib import contextmanager
import os
from pathlib import Path
import select
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time


def stop_child(process):
    if process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()


@contextmanager
def virtual_display(work):
    cookie = os.urandom(16).hex()
    authority = work / "Xauthority"
    authority.touch(mode=0o600)
    xauth = ["xauth", "-f", str(authority)]
    subprocess.run([*xauth, "add", ":0", ".", cookie], check=True, timeout=5)
    read_fd, write_fd = os.pipe()
    with os.fdopen(read_fd, "rb") as ready, os.fdopen(write_fd, "wb") as notify, \
            (work / "Xvfb.log").open("w+") as log:
        fd = notify.fileno()
        with subprocess.Popen(["Xvfb", "-displayfd", str(fd), "-auth", str(authority),
                               "-screen", "0", "1024x768x24", "-nolisten", "tcp", "-noreset"],
                              pass_fds=(fd,), stderr=log) as server:
            try:
                notify.close()
                if not select.select([ready], [], [], 10)[0]:
                    raise TimeoutError("Xvfb did not report its display number")
                number = os.read(ready.fileno(), 32).strip()
                if not number.isdigit():
                    log.seek(0)
                    raise RuntimeError(f"Xvfb failed to start\n{log.read()}")
                display = ":" + number.decode("ascii")
                if display != ":0":
                    subprocess.run([*xauth, "add", display, ".", cookie], check=True, timeout=5)
                yield display, authority
            finally:
                stop_child(server)


@contextmanager
def x11_window_manager():
    # SDL3 desktop fullscreen is acknowledged by the X11 window manager.
    with subprocess.Popen(["openbox", "--sm-disable"], stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL) as manager:
        try:
            deadline = time.monotonic() + 8
            while manager.poll() is None and time.monotonic() < deadline:
                result = subprocess.run(["xprop", "-root", "_NET_SUPPORTING_WM_CHECK"],
                                        capture_output=True, text=True, timeout=5)
                if result.returncode == 0 and "window id #" in result.stdout:
                    break
                time.sleep(0.05)
            else:
                raise AssertionError("Openbox did not register on the X11 test display")
            yield
        finally:
            stop_child(manager)


def verify(binary, image, work):
    # Default logical canvas is 640 x 534 for a 640 x 480 guest.
    logical_width, logical_height = 640, 534
    original = ("# Keep this comment\nscsi0 = disk.img\nram = 32\n"
                "scsi3 = media.iso\nnosound = yes\nnosplash = yes\n")
    config = work / "bebox.cfg"
    log = work / "bebox.log"
    config.write_text(original)
    shutil.copyfile(image, work / "disk.img")
    (work / "media.iso").write_bytes(bytes(4096))
    with (work / "floppy.img").open("wb") as image_file:
        image_file.truncate(1440 * 1024)
    (work / "shared").mkdir()
    existing_shot = work / "bebox_0001.bmp"
    existing_shot.write_bytes(b"Keep an existing screenshot")

    def xdotool(*args, check=True):
        return subprocess.run(["xdotool", *args], check=check, text=True,
                              capture_output=True, timeout=5).stdout.strip()

    def wait_for(predicate, what, seconds=35):
        end = time.monotonic() + seconds
        while running.poll() is None and time.monotonic() < end:
            if result := predicate():
                return result
            time.sleep(0.15)
        raise AssertionError(f"{what}\n{log.read_text(errors='replace')}")

    def window(title):
        return wait_for(lambda: visible(title), title)[0]

    def visible(title):
        return xdotool("search", "--onlyvisible", "--name", f"^{title}$", check=False).splitlines()

    def click(win, x, y):
        xdotool("mousemove", "--window", win, str(x), str(y), "sleep", "0.12", "click", "1")

    def window_dimensions(win):
        geometry = dict(line.split("=", 1) for line in
                        xdotool("getwindowgeometry", "--shell", win).splitlines())
        return int(geometry["WIDTH"]), int(geometry["HEIGHT"])

    def chrome_action(guest, x, y):
        width, height = window_dimensions(guest)
        # Positive offsets are from the top/left, negative offsets from the bottom/right.
        x = x if x >= 0 else width + x
        y = y if y >= 0 else height + y
        xdotool("windowmove", guest, "10", "10")
        xdotool("windowfocus", guest)
        click(guest, x, y)

    def fixed_chrome(guest):
        width, height = window_dimensions(guest)
        if shutil.which("import"):
            rgb = subprocess.run(["import", "-window", guest, "-depth", "8", "rgb:-"],
                                 check=True, capture_output=True, timeout=5).stdout
            if len(rgb) != width * height * 3:
                return False

            def pixel(x, y):
                offset = (y * width + x) * 3
                return rgb[offset:offset + 3]

            return (pixel(0, 28) == bytes.fromhex("212b39") and
                    pixel(width - 1, 29) == bytes.fromhex("3d5068") and
                    pixel(0, height - 24) == bytes.fromhex("3d5068") and
                    pixel(width - 1, height - 23) == bytes.fromhex("181f29") and
                    pixel(0, 30) == b"\0\0\0" and pixel(width - 1, height - 25) == b"\0\0\0")
        return True

    def open_settings(guest, title, item_y):
        def show_settings():
            found = visible(title)
            if found:
                return found[0]
            if window_dimensions(guest)[1] >= logical_height:
                chrome_action(guest, 180, 15)
                click(guest, 215, item_y)
            return None

        live = wait_for(show_settings, title)
        xdotool("windowfocus", live)
        return live

    def open_live(guest):
        return open_settings(guest, "Blink603 Settings", 45)

    def open_hardware(guest):
        return open_settings(guest, "Blink603 Hardware Settings", 67)

    def ready(count, ram):
        wait_for(lambda: log.read_text(errors="replace").count(f"machine ready: {ram} MB") == count,
                 f"Could not start with {ram} MB")

    env = dict(os.environ, SDL_VIDEO_DRIVER="x11", SDL_AUDIO_DRIVER="dummy")
    with log.open("wb") as stream:
        with subprocess.Popen(["stdbuf", "-oL", "-eL", binary, "-local"], env=env, cwd=work,
                              stdout=stream, stderr=subprocess.STDOUT) as running:
            try:
                guest = window("Blink603")
                hardware = open_hardware(guest)
                xdotool("key", "--delay", "100", "ctrl+Tab", "Down", "Down", "ctrl+a")
                xdotool("type", "--", "missing.img")
                wait_for(lambda: window_dimensions(hardware) == (760, 442), "Disk tab did not fit its rows")
                click(hardware, 650, 420)
                info = window("Hardware settings")
                xdotool("windowfocus", info)
                xdotool("key", "Return")
                wait_for(lambda: not visible("Hardware settings"), "The rollback dialog did not close")
                ready(2, 32)
                assert config.read_text() == original and window("Blink603") == guest

                hardware = open_hardware(guest)
                xdotool("key", "Right")
                click(hardware, 550, 150)  # bbvideo is the middle display option.
                click(hardware, 550, 182)
                click(hardware, 80, 156)  # Media & Sharing
                click(hardware, 390, 182)  # Shared folder
                xdotool("type", "--", "shared")
                xdotool("key", "--delay", "100", "Down", "shift+Right", "Down", "Right")
                settings_height = 442
                wait_for(lambda: window_dimensions(hardware) == (760, settings_height),
                         "Media & Sharing did not fit its rows")
                click(hardware, 650, settings_height - 22)
                ready(1, 48)
                assert window("Blink603") == guest
                configured = config.read_text()
                assert configured.startswith(original) and "ram = 48" in configured
                assert "bbvideo = yes" in configured and "voodoo1tmu = yes" in configured
                assert 'share = "shared"' in configured and "sharefree = 16" in configured
                assert "slowide = yes" in configured
                assert "ide: drive 1: bebox_share.img," in log.read_text()
                assert "Voodoo PCI function enabled (1 TMU configuration)" in log.read_text()
                screenshot = work / "bebox_0002.bmp"

                wait_for(lambda: window_dimensions(guest) == (logical_width, logical_height),
                         "The desktop did not reach its default window size")
                xdotool("windowsize", "--sync", guest, "880", "690")
                wait_for(lambda: window_dimensions(guest) == (880, 690), "Resize did not take effect")
                # A click in the side margin must leave the controls accessible.
                wait_for(lambda: fixed_chrome(guest), "The chrome did not reach the window edges")
                click(guest, 10, 240)
                chrome_action(guest, 180, 15)
                click(guest, 100, 240)
                xdotool("key", "--delay", "100", "F4", "Escape")

                chrome_action(guest, -91, -12)
                disc_dialog = window("Blink603 CD Drive")
                xdotool("windowfocus", disc_dialog)
                xdotool("key", "Escape")
                wait_for(lambda: not visible("Blink603 CD Drive"), "The CD picker did not close")

                chrome_action(guest, -202, -12)
                floppy_dialog = window("Blink603 Floppy Drive")
                xdotool("windowfocus", floppy_dialog)
                xdotool("type", "--", "floppy.img")
                xdotool("key", "Return")
                wait_for(lambda: not visible("Blink603 Floppy Drive"), "The floppy image did not mount")

                chrome_action(guest, -202, -12)
                floppy_dialog = window("Blink603 Floppy Drive")
                click(floppy_dialog, 65, 192)
                wait_for(lambda: not visible("Blink603 Floppy Drive"), "The floppy image did not eject")

                def complete_bitmap():
                    if not screenshot.exists():
                        chrome_action(guest, 150, 15)
                        return None
                    data = screenshot.read_bytes() if screenshot.exists() else b""
                    return data if len(data) >= 54 and struct.unpack_from("<I", data, 2)[0] == len(data) else None

                data = wait_for(complete_bitmap, "The screenshot button did not write a bitmap")
                assert existing_shot.read_bytes() == b"Keep an existing screenshot"
                assert data[:2] == b"BM" and struct.unpack_from("<I", data, 2)[0] == len(data)
                assert struct.unpack_from("<ii", data, 18) == (640, 480)

                def speed_changed():
                    if "bebox: speed unlimited" in log.read_text(errors="replace"):
                        return True
                    xdotool("key", "--delay", "100", "F4", "Down", "Down", "Down", "Right", "Return")
                    return False

                wait_for(speed_changed, "The speed button did not change the pacing mode")

                saved = config.read_text()
                live = open_live(guest)
                click(live, 238, 83)
                click(live, 230, 128)
                wait_for(lambda: not visible("Blink603 Settings"), "Cancel did not close settings")
                assert config.read_text() == saved

                live = open_live(guest)
                click(live, 205, 23)
                click(live, 205, 53)
                click(live, 238, 83)
                click(live, 335, 128)
                wait_for(lambda: not visible("Blink603 Settings"), "Save did not close settings")
                assert config.read_text().endswith("fast = no\nnosound = yes\nvolume = 40\n")

                chrome_action(guest, -18, 15)
                wait_for(lambda: "bebox: display full screen" in log.read_text(errors="replace"),
                         "Full screen did not open")
                xdotool("windowfocus", guest)
                xdotool("key", "alt+Return")
                wait_for(lambda: "bebox: display windowed" in log.read_text(errors="replace"),
                         "Alt+Enter did not restore windowed mode")
                wait_for(lambda: window_dimensions(guest) == (880, 690), "Window size did not restore")
                wait_for(lambda: fixed_chrome(guest), "The chrome did not restore after full screen")

            finally:
                stop_child(running)
    print("hardware_settings: verified rollback, restart, BMP capture, speed control, and mouse-driven settings")


def verify_setup_picker(binary, image, work):
    work.mkdir()
    boot = work / "only-image.img"
    shutil.copyfile(image, boot)
    env = dict(os.environ, SDL_VIDEO_DRIVER="x11", SDL_AUDIO_DRIVER="dummy")

    def xdo(*args):
        return subprocess.run(["xdotool", *args], check=True, timeout=5)

    startup_log = work.parent / "setup.log"

    def window(title):
        deadline = time.monotonic() + 15
        while guest.poll() is None and time.monotonic() < deadline:
            search = subprocess.run(["xdotool", "search", "--onlyvisible", "--name", f"^{title}$"],
                                    text=True, capture_output=True, timeout=5)
            if search.returncode == 0 and search.stdout.strip():
                return search.stdout.splitlines()[0]
            time.sleep(0.1)
        raise AssertionError(f"Window did not appear: {title}\n{startup_log.read_text(errors='replace')}")

    with startup_log.open("wb") as stream, subprocess.Popen(
            [binary, "-local"], env=env, cwd=work, stdout=stream, stderr=subprocess.STDOUT) as guest:
        try:
            setup = window("New Blink603")
            xdo("windowfocus", setup, "key", "--delay", "140", "Tab", "Return")
            picker = window("Choose an image")
            xdo("windowfocus", picker, "key", "--delay", "140", "End", "Return")
            xdo("windowfocus", setup, "key", "Return")
            config = work / "bebox.cfg"
            for _ in range(80):
                if config.is_file() and f'scsi0 = "{boot}"' in config.read_text():
                    break
                time.sleep(0.1)
            else:
                raise AssertionError(f"The selected boot image was not saved\n{startup_log.read_text(errors='replace')}")
            window("Blink603")
        finally:
            stop_child(guest)


def interrupted(signum, _frame):
    raise SystemExit(128 + signum)


if __name__ == "__main__":
    binary, image = (Path(path).resolve() for path in sys.argv[1:3])
    dependencies = ("Xvfb", "xauth", "xdotool", "stdbuf", "openbox", "xprop")
    if not image.is_file() or not all(shutil.which(tool) for tool in dependencies):
        sys.exit(77)
    signal.signal(signal.SIGTERM, interrupted)
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        with virtual_display(work) as (display, authority):
            os.environ.update(DISPLAY=display, XAUTHORITY=str(authority))
            with x11_window_manager():
                verify(binary, image, work)
                verify_setup_picker(binary, image, work / "new-machine")
