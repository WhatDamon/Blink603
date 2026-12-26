#!/usr/bin/env python3
"""Verify instance creation, isolation, locking and suspend through the SDL manager."""
from contextlib import contextmanager
import ctypes
import fcntl
import os
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
from urllib.parse import unquote, urlsplit

from hardware_settings_test import stop_child, virtual_display


def request_window_close(display, window):
    """Send the same close request as an X11 window manager."""
    from ctypes import c_char_p, c_int, c_long, c_ulong, c_void_p

    class ClientMessage(ctypes.Structure):
        _fields_ = [("type", c_int), ("serial", c_ulong), ("send_event", c_int),
                    ("display", c_void_p), ("window", c_ulong), ("message_type", c_ulong),
                    ("format", c_int), ("data", c_long * 5)]

    class XEvent(ctypes.Union):
        _fields_ = [("client", ClientMessage), ("pad", c_long * 24)]

    x11 = ctypes.CDLL("libX11.so.6")
    x11.XOpenDisplay.argtypes = (c_char_p,)
    x11.XOpenDisplay.restype = c_void_p
    x11.XInternAtom.argtypes = (c_void_p, c_char_p, c_int)
    x11.XInternAtom.restype = c_ulong
    x11.XSendEvent.argtypes = (c_void_p, c_ulong, c_int, c_long, ctypes.POINTER(XEvent))
    x11.XCloseDisplay.argtypes = (c_void_p,)
    connection = x11.XOpenDisplay(display.encode())
    assert connection
    try:
        event = XEvent()
        event.client.type = 33  # ClientMessage
        event.client.window = int(window)
        event.client.message_type = x11.XInternAtom(connection, b"WM_PROTOCOLS", 0)
        event.client.format = 32
        event.client.data[0] = x11.XInternAtom(connection, b"WM_DELETE_WINDOW", 0)
        assert x11.XSendEvent(connection, int(window), 0, 0, ctypes.byref(event))
    finally:
        x11.XCloseDisplay(connection)


def exercise(binary, image, work, env, *, offline):
    data_home = Path(env["XDG_DATA_HOME"])
    legacy = data_home / "bebox" / "instances"
    root = data_home / "blink603" / "instances"
    local_config = work / "bebox.cfg"
    local_config.write_text("headless = yes\nseconds = 0\n")

    def xdo(*args, check=True):
        return subprocess.run(["xdotool", *args], check=check, capture_output=True,
                              env=env, text=True, timeout=5).stdout.strip()

    def wait_for(predicate, message):
        deadline = time.monotonic() + 25
        while time.monotonic() < deadline:
            if value := predicate():
                return value
            time.sleep(0.10)
        raise AssertionError(message)

    def window(title):
        return wait_for(lambda: xdo("search", "--onlyvisible", "--name",
                                    f"^{title}$", check=False).splitlines(), title)[0]

    def key(win, *keys):
        xdo("windowfocus", win, "key", "--delay", "120", *keys)

    def click(win, x, y):
        xdo("windowfocus", win, "mousemove", "--window", win, str(x), str(y),
            "sleep", "0.12", "click", "1")

    def drag(win, start, end, y):
        xdo("windowfocus", win, "mousemove", "--window", win, str(start), str(y),
            "sleep", "0.12", "mousedown", "1", "sleep", "0.12",
            "mousemove", "--window", win, str(end), str(y), "sleep", "0.12", "mouseup", "1")

    def submit_setup(setup, x, y, created, message):
        # Preflight runs in the background. The action becomes available
        # after the check, which can take longer on a busy test host.
        def submit_when_ready():
            if item := created():
                return item
            xdo("windowfocus", setup, "mousemove", "--window", setup, str(x), str(y),
                "sleep", "0.12", "click", "1", check=False)
            return created()
        return wait_for(submit_when_ready, message)

    def library_action(win, height, offset):
        click(win, 34, height - 12)
        click(win, 100, height - offset)

    def instance_action(win, y):
        click(win, 482, 107)
        click(win, 441, y)

    def delete_action(win):
        instance_action(win, 220)

    def type_text(text):
        xdo("type", "--", str(text))

    @contextmanager
    def manager():
        with (work / "manager.log").open("ab") as log, subprocess.Popen(
                [binary], cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT) as proc:
            try:
                yield proc
            finally:
                stop_child(proc)

    def next_wizard_page(setup, page):
        title = ("New Blink603", "New Blink603 - Media", "New Blink603 - Boot & Hardware",
                 "New Blink603 - Review & Create")[page]

        def advance():
            if xdo("getwindowname", setup, check=False) == title:
                return True
            click(setup, 530, 437)
            return False

        wait_for(advance, title)

    def create(win, name, *, accelerated=False, start_now=False):
        key(win, "ctrl+n")
        setup = window("New Blink603")
        assert window("Blink603 Instances") == win, "Setup hid the manager"
        next_wizard_page(setup, 1)
        xdo("windowfocus", setup)
        type_text(image)
        next_wizard_page(setup, 2)
        click(setup, 453, 121)  # Direct boot
        if accelerated:
            click(setup, 598, 229)  # 64 MiB
            click(setup, 598, 269)  # 603e
            click(setup, 598, 309)  # bbvideo
            click(setup, 598, 349)  # 1 TMU
        next_wizard_page(setup, 3)
        if name is None:
            name = "Setup test"
        else:
            click(setup, 300, 105)
            drag(setup, 600, 228, 105)
            type_text(name)
        x, y = (540 if start_now else 370), 437
        instance = submit_setup(setup, x, y, lambda: next((d for d in root.glob("instance-*")
                                                          if (d / "name").exists() and
                                                          (d / "name").read_text().strip() == name), None), name)
        assert window("Blink603 Instances") == win
        return instance

    def verify_nested_close(win, proc):
        def browse_new_instance():
            key(win, "ctrl+n")
            setup = window("New Blink603")
            next_wizard_page(setup, 1)
            click(setup, 565, 120)
            window("Choose a hard disk image")
            return setup

        setup = browse_new_instance()
        request_window_close(env["DISPLAY"], setup)
        wait_for(lambda: not xdo("search", "--onlyvisible", "--name",
                                 "^(New Blink603.*|Choose a hard disk image)$", check=False),
                 "Closing setup left the file picker or setup open")
        wait_for(lambda: xdo("getwindowfocus", check=False) == win,
                 "Closing setup did not restore manager focus")
        assert proc.poll() is None and window("Blink603 Instances") == win

        browse_new_instance()
        request_window_close(env["DISPLAY"], win)
        assert proc.wait(timeout=5) == 0
        assert not xdo("search", "--onlyvisible", "--name", "^(New Blink603.*|Choose a hard disk image)$", check=False)

    def verify_offline_settings(win, first, second, disk_a):
        click(win, 405, 107)
        settings = window("Blink603 Instance Settings")
        if shutil.which("xprop", path=env.get("PATH")):
            transient = subprocess.run(["xprop", "-id", settings, "WM_TRANSIENT_FOR"],
                                       check=True, capture_output=True, env=env, text=True,
                                       timeout=5).stdout
            # SDL can use the X11 root window as a decoration fallback.
            assert hex(int(win)) not in transient.split(), transient
        locked = subprocess.run([binary, "-instance", str(first)], env=env, cwd=work,
                                capture_output=True, timeout=5)
        assert locked.returncode != 0 and b"being edited" in locked.stderr
        click(settings, 80, 156)  # Hardware
        key(settings, "Right", "Escape")
        assert "ram = 48" not in (first / "bebox.cfg").read_text()

        with (first / "bebox.cfg").open("a") as config_file:
            config_file.write(f'scsi0 = "{disk_a}"\n')
        placeholder = first / "bebox.sav"
        if offline:
            placeholder.mkdir()
        key(win, "ctrl+e")
        settings = window("Blink603 Instance Settings")
        click(settings, 80, 156)  # Hardware
        key(settings, "Right")
        click(settings, 80, 106)  # Runtime
        key(settings, "Down", "Down", "Left", "Down", "Return")
        wait_for(lambda: "ram = 48" in (first / "bebox.cfg").read_text(), "offline hardware save")
        assert "volume = 95" in (first / "bebox.cfg").read_text()
        assert [line for line in (first / "bebox.cfg").read_text().splitlines()
                if line.startswith("scsi0 = ")][-1] == 'scsi0 = "beos.img"'
        assert "ram = 48" not in (second / "bebox.cfg").read_text()
        assert not (first / "run.log").exists()
        if offline:
            placeholder.rmdir()
        assert local_config.read_text() == "headless = yes\nseconds = 0\n"

    def verify_general_settings(win, first, second):
        name = first / "name"
        config = first / "bebox.cfg"
        other_name = (second / "name").read_bytes()
        original = name.read_bytes()
        saved_config = config.read_bytes()
        pending = first / "bebox.cfg.pending"
        pending.write_bytes(b"ram = 64\n")
        key(win, "F2")
        settings = window("Blink603 Instance Settings")
        type_text("Discard this name")
        click(settings, 602, 286)  # Classic
        key(settings, "Escape")
        assert name.read_bytes() == original

        click(win, 405, 107)
        settings = window("Blink603 Instance Settings")
        click(settings, 602, 286)  # Classic
        click(settings, 650, 420)
        wait_for(lambda: name.read_bytes() == original + b"icon=classic\n", "Classic icon save")

        key(win, "ctrl+e")
        settings = window("Blink603 Instance Settings")
        key(settings, "Tab", "Left", "Return")
        wait_for(lambda: name.read_bytes() == original + b"icon=mosaic\n", "persisted icon selection")

        key(win, "ctrl+e")
        settings = window("Blink603 Instance Settings")
        click(settings, 231, 165)  # Automatic
        click(settings, 650, 420)
        wait_for(lambda: name.read_bytes() == original, "restoring the automatic icon")
        assert config.read_bytes() == saved_config and pending.read_bytes() == b"ram = 64\n"
        assert (second / "name").read_bytes() == other_name
        key(win, "ctrl+e")
        settings = window("Blink603 Instance Settings")
        click(settings, 81, 70)  # Display
        key(settings, "Right", "Tab", "Right", "Return")
        display = first / "display"
        wait_for(lambda: display.exists() and display.read_text() == "sizing=integer\nfilter=nearest\n",
                 "Display preferences did not save")
        assert config.read_bytes() == saved_config and pending.read_bytes() == b"ram = 64\n"
        assert not (second / "display").exists()

        pending.unlink()

        config.write_bytes(b"unrecognized configuration\n")
        key(win, "F2")
        settings = window("Blink603 Instance Settings")
        type_text("Temporarily renamed")
        key(settings, "Return")
        wait_for(lambda: name.read_bytes() == b"Temporarily renamed\n", "rename with unreadable hardware settings")
        key(win, "F2")
        settings = window("Blink603 Instance Settings")
        type_text(original.decode().strip())
        key(settings, "Return")
        wait_for(lambda: name.read_bytes() == original, "restore the instance name")
        config.write_bytes(saved_config)

    def verify_connection_settings(win, instance):
        click(win, 405, 107)
        settings = window("Blink603 Instance Settings")
        click(settings, 80, 300)  # Connections
        click(settings, 540, 86)  # NAT
        click(settings, 550, 150)  # Port forwarding
        click(settings, 595, 86)  # Add
        click(settings, 390, 182)
        type_text("2323")
        click(settings, 390, 214)
        type_text("23")
        click(settings, 650, 420)  # Done
        click(settings, 550, 182)  # Port 1 on Connections
        click(settings, 663, 86)  # Listen
        click(settings, 390, 182)
        type_text("2324")
        click(settings, 650, 420)  # Done
        click(settings, 650, 420)  # Save both forms
        config = instance / "bebox.cfg"
        wait_for(lambda: 'serial1 = "tcp-listen:127.0.0.1:2324"' in config.read_text(),
                 "Serial form did not save the numeric endpoint")
        assert 'netforward = "tcp:2323:23"' in config.read_text()
        assert "nat = yes" in config.read_text()

    def verify_failed_suspend_shutdown():
        probe = work / "suspend-probe"
        probe.mkdir()
        (probe / "name").write_text("Suspend signal probe\n")
        (probe / "probe.rom").write_bytes(bytes(256) + bytes.fromhex("48000000"))
        (probe / "bebox.cfg").write_text("romdump = probe.rom\nnosound = yes\n")
        blocked = probe / "bebox.sav"
        blocked.mkdir()
        with (probe / "run.log").open("wb") as log, subprocess.Popen(
                [binary, "-instance", probe], cwd=work, env=env,
                stdout=log, stderr=subprocess.STDOUT) as guest_proc:
            try:
                guest = window("Suspend signal probe - Blink603")
                request_window_close(env["DISPLAY"], guest)
                key(window("Close Blink603"), "Right", "Return")
                window("Could not suspend Blink603")
                guest_proc.terminate()
                assert guest_proc.wait(timeout=3) == 0
                assert blocked.is_dir()
            finally:
                stop_child(guest_proc)

    def verify_model_switch(win):
        optical = work / "switch.iso"
        shutil.copyfile(image, optical)
        key(win, "ctrl+n")
        setup = window("New Blink603")
        click(setup, 135, 206)  # Install from CD
        next_wizard_page(setup, 1)
        type_text(optical)
        next_wizard_page(setup, 2)
        click(setup, 405, 437)  # Back to Media
        click(setup, 405, 437)  # Back to Machine & Purpose
        click(setup, 460, 121)  # Hobbit
        next_wizard_page(setup, 1)
        click(setup, 530, 437)
        assert xdo("getwindowname", setup) == "New Blink603 - Media"
        click(setup, 405, 437)
        click(setup, 135, 121)  # PowerPC draft still has the disc
        next_wizard_page(setup, 1)
        next_wizard_page(setup, 2)
        click(setup, 450, 121)
        next_wizard_page(setup, 3)
        replacement = optical.with_name("replacement.iso")
        shutil.copyfile(optical, replacement)
        replacement.replace(optical)
        click(setup, 370, 437)
        assert window("New Blink603 - Media") == setup
        assert not list(root.glob("instance-*")), "Setup published media that replaced the reviewed file"
        next_wizard_page(setup, 2)
        next_wizard_page(setup, 3)
        item = submit_setup(setup, 370, 437, lambda: next(iter(root.glob("instance-*/bebox.cfg")), None),
                            "switching back lost the selected disc")
        assert f'scsi3 = "{optical}"' in item.read_text()
        assert "cpu = 603" in item.read_text()
        return item.parent

    def verify_create_and_start_failure(win):
        key(win, "ctrl+n")
        setup = window("New Blink603")
        next_wizard_page(setup, 1)
        type_text(image)
        next_wizard_page(setup, 2)
        click(setup, 450, 121)
        next_wizard_page(setup, 3)
        config = submit_setup(setup, 540, 437, lambda: next(iter(root.glob("instance-*/bebox.cfg")), None),
                              "create and start did not publish the instance")
        log = config.parent / "run.log"
        wait_for(lambda: log.is_file() and "not a PEF container" in log.read_text(errors="replace"),
                 "create and start did not attempt to boot the synthetic disk")
        assert config.is_file() and (config.parent / "beos.img").is_file()
        opened = Path(env["BLINK603_TEST_OPENED"])
        def open_details_log():
            click(win, 305, 217)
            return opened.is_file() and unquote(urlsplit(opened.read_text().strip()).path) == str(log)
        wait_for(open_details_log, "startup failure did not offer its run log in the instance details")
        click(win, 427, 217)
        boot_settings = window("Blink603 Instance Settings")
        click(boot_settings, 650, 148)  # Hard Disks Only
        click(boot_settings, 660, 420)
        wait_for(lambda: "boot_disk_only = yes" in config.read_text(), "boot target save")
        return config.parent

    def verify_firmware_boot(win):
        optical = work / "firmware-only.iso"
        optical.write_bytes(bytes(4096))
        firmware = work / "00-firmware"
        firmware.mkdir()
        (firmware / "bootnub.rom").write_bytes(bytes(0x4000))
        (firmware / "bootmain.rom").write_bytes(b"setup test")
        key(win, "ctrl+n")
        setup = window("New Blink603")
        click(setup, 135, 206)
        next_wizard_page(setup, 1)
        type_text(optical)
        next_wizard_page(setup, 2)
        click(setup, 450, 121)  # Direct boot is unavailable for this disc.
        click(setup, 530, 437)
        assert xdo("getwindowname", setup) == "New Blink603 - Boot & Hardware"
        click(setup, 145, 121)
        click(setup, 562, 161)
        picker = window("Choose BeBox Firmware Folder")
        key(picker, "Home", "Return")
        click(picker, 510, 370)
        next_wizard_page(setup, 3)
        config = submit_setup(setup, 370, 437, lambda: next(iter(root.glob("instance-*/bebox.cfg")), None),
                              "Setup did not publish the disc with firmware")
        settings = config.read_text()
        assert f'rom = "{firmware.resolve()}"' in settings
        assert f'scsi3 = "{optical}"' in settings and "s3 = no" in settings
        return config.parent

    if offline:
        verify_failed_suspend_shutdown()
        # A managed disk and configuration survive the loss of the name file.
        damaged = root / "instance-repair"
        damaged.mkdir(parents=True)
        shutil.copyfile(image, damaged / "beos.img")
        config = damaged / "bebox.cfg"
        config.write_text("scsi0 = beos.img\n")
        with manager() as proc:
            win = window("Blink603 Instances")
            key(win, "Return", "F2")
            settings = window("Blink603 Instance Settings")
            type_text("Recovered")
            click(settings, 650, 420)
            wait_for(lambda: (damaged / "name").is_file(), "could not repair instance name")
            assert (damaged / "name").read_text().strip() == "Recovered"
            key(win, "Escape")
            assert proc.wait(timeout=5) == 0
        config.unlink()
        with manager() as proc:
            win = window("Blink603 Instances")
            key(win, "Return", "F2")
            settings = window("Blink603 Instance Settings")
            assert not config.exists() and not (damaged / "run.log").exists()
            (damaged / "probe.rom").write_bytes(bytes(256) + bytes.fromhex("48000000"))
            config.write_text("romdump = probe.rom\nseconds = 0\nnosound = yes\nnosplash = yes\n")
            key(settings, "Escape")
            key(win, "Return")
            log = damaged / "run.log"
            wait_for(lambda: log.is_file() and "machine ready" in log.read_text(errors="replace"),
                     "external repair was not recognized after returning to the manager")
            key(win, "Escape")
            assert proc.wait(timeout=5) == 0
        assert (damaged / "beos.img").read_bytes() == image.read_bytes()
        shutil.rmtree(damaged)
        with manager() as proc:
            win = window("Blink603 Instances")
            default_named = create(win, None)
            assert (default_named / "name").read_text().strip() == "Setup test"
            verify_connection_settings(win, default_named)
            shutil.rmtree(default_named)
            key(win, "Escape")
            assert proc.wait(timeout=5) == 0
        with manager() as proc:
            win = window("Blink603 Instances")
            model_checked = verify_model_switch(win)
            key(win, "Escape")
            assert proc.wait(timeout=5) == 0
            shutil.rmtree(model_checked)
        with manager() as proc:
            win = window("Blink603 Instances")
            failed_start = verify_create_and_start_failure(win)
            key(win, "Escape")
            assert proc.wait(timeout=5) == 0
            shutil.rmtree(failed_start)
        with manager() as proc:
            win = window("Blink603 Instances")
            firmware_boot = verify_firmware_boot(win)
            key(win, "Escape")
            assert proc.wait(timeout=5) == 0
            shutil.rmtree(firmware_boot)
        with manager() as proc:
            win = window("Blink603 Instances")
            first = create(win, "BeOS A")
            second = create(win, "BeOS B")
            disk_a = first / "beos.img"
            assert disk_a.read_bytes() == image.read_bytes()
            assert not os.path.samefile(disk_a, image)
            key(win, "Home")
            verify_offline_settings(win, first, second, disk_a)
            verify_general_settings(win, first, second)
            config = first / "bebox.cfg"
            assert 'scsi3 = "empty-cd"' in config.read_text(), "A new PowerPC instance needs a CD drive"
            with config.open("a") as stream:
                stream.write('scsi3 = ""\n')
            # Reopen the manager so it loads this older instance configuration.
            key(win, "Escape")
            assert proc.wait(timeout=5) == 0
        with manager() as proc:
            win = window("Blink603 Instances")
            key(win, "Home")
            instance_action(win, 193)

            def has_cd_drive():
                values = [line for line in config.read_text().splitlines() if line.startswith("scsi3 =")]
                return values[-1] == 'scsi3 = "empty-cd"'

            wait_for(has_cd_drive, "CD drive was not added")
            instance_action(win, 193)
            key(win, "Escape")
            instance_action(win, 142)
            naming = window("Blink603 Instance Settings")
            key(naming, "ctrl+a")
            type_text("BeOS A renamed")
            key(naming, "Return")
            wait_for(lambda: (first / "name").read_text().strip() == "BeOS A renamed", "menu rename")
            key(win, "ctrl+m", "Down", "Return")
            about = window("About Blink603")
            key(about, "Escape")
            verify_nested_close(win, proc)
        return

    previous = legacy / "Previous Instance"
    previous.mkdir(parents=True)
    (previous / "name").write_text("Previous BeOS\n")
    (previous / "bebox.cfg").write_text('scsi0 = "beos.img"\n')
    (previous / "beos.img").write_bytes(b"existing disk")
    old_preference = legacy / ".library"
    old_preference.write_text(f"{legacy}\n")

    firmware = work / "00-firmware"
    firmware.mkdir()
    (firmware / "bootnub.rom").write_bytes(bytes(0x4000))
    (firmware / "bootmain.rom").write_bytes(b"setup test")
    rom_preference = Path(env["XDG_CONFIG_HOME"]) / "blink603" / "rom-directory"
    with manager():
        win = window("Blink603 Instances")
        key(win, "ctrl+comma")
        preferences = window("Blink603 Preferences")
        click(preferences, 527, 57)
        picker = window("Choose BeBox Firmware Folder")
        assert window("Blink603 Instances") == win
        assert window("Blink603 Preferences") == preferences
        click(picker, 510, 370)
        assert window("Blink603 Preferences") == preferences
        click(preferences, 537, 212)
        wait_for(lambda: not xdo("search", "--onlyvisible", "--name",
                                 "^Blink603 Preferences$", check=False),
                 "invalid folder could not be discarded")
        assert not rom_preference.exists()
        key(win, "ctrl+comma")
        preferences = window("Blink603 Preferences")
        click(preferences, 527, 57)
        picker = window("Choose BeBox Firmware Folder")
        key(picker, "Home", "Return")
        click(picker, 510, 370)
        click(preferences, 537, 212)
        wait_for(rom_preference.is_file, "firmware preference was not saved")
        assert rom_preference.read_text() == f"{firmware.resolve()}\n"

    with manager() as proc:
        win = window("Blink603 Instances")
        started = create(win, "Start QA", start_now=True)
        guest = window("Start QA - Blink603")
        guest_pid = int(xdo("getwindowpid", guest))
        proc.terminate()
        assert proc.wait(timeout=8) == 0
        assert not Path(f"/proc/{guest_pid}").exists()
        shutil.rmtree(started)

    with manager() as proc:
        win = window("Blink603 Instances")
        assert previous.is_dir(), "opening the manager moved the previous default library"
        assert (previous / "beos.img").read_bytes() == b"existing disk"
        assert old_preference.read_text() == f"{legacy}\n"
        assert list(root.iterdir()) == [], "the current default library should start empty"
        click(win, 815, 23)
        click(win, 800, 83)
        about = window("About Blink603")
        assert window("Blink603 Instances") == win
        key(about, "Escape")
        wait_for(lambda: xdo("getwindowfocus", check=False) == win,
                 "About did not return focus to the manager")
        first = create(win, "BeOS A")
        second = create(win, "BeOS B", accelerated=True)
        disk_a, disk_b = first / "beos.img", second / "beos.img"
        assert not os.path.samefile(disk_a, image)
        assert not os.path.samefile(disk_a, disk_b)
        assert disk_a.stat().st_size == disk_b.stat().st_size == image.stat().st_size
        for instance in (first, second):
            cfg = (instance / "bebox.cfg").read_text()
            assert 'scsi0 = "beos.img"' in cfg
        assert "ram = 32" in (first / "bebox.cfg").read_text()
        assert "ram = 64" in (second / "bebox.cfg").read_text()
        assert "bbvideo = no\n" in (first / "bebox.cfg").read_text()
        assert "s3 = no\n" in (first / "bebox.cfg").read_text()
        assert "voodoo = no\n" in (first / "bebox.cfg").read_text()
        assert "bbvideo = yes\n" in (second / "bebox.cfg").read_text()
        assert "s3 = no\n" in (second / "bebox.cfg").read_text()
        assert "voodoo = yes\n" in (second / "bebox.cfg").read_text()
        assert "voodoo1tmu = yes\n" in (second / "bebox.cfg").read_text()

        bmp_header = struct.pack("<2sIHHIIiiHHIIiiII", b"BM", 70, 0, 0, 54,
                                 40, 2, 2, 1, 24, 0, 16, 0, 0, 0, 0)
        (second / "bebox_0001.bmp").write_bytes(bmp_header + bytes(16))
        (second / "bebox_0002.bmp").write_bytes(bmp_header + (b"\x50\x80\x17" * 2 + bytes(2)) * 2)
        key(win, "Home", "ctrl+f")
        type_text("temporary")
        drag(win, 14, 185, 67)
        type_text("bEoS b")
        key(win, "Down", "Up")
        xdo("windowsize", "--sync", win, "760", "448")
        if shutil.which("import", path=env.get("PATH")):
            def latest_preview_visible():
                pixels = subprocess.run(["import", "-window", win, "-depth", "8", "rgb:-"],
                                        check=True, capture_output=True, env=env, timeout=5).stdout
                center = (245 * 760 + 630) * 3
                return len(pixels) == 760 * 448 * 3 and pixels[center:center + 3] == b"\x17\x80\x50"

            wait_for(latest_preview_visible, "preview did not show the latest screenshot of the selected instance")
            pixels = subprocess.run(["import", "-window", win, "-depth", "8", "rgb:-"],
                                    check=True, capture_output=True, env=env, timeout=5).stdout

            def pixel(x, y):
                offset = (y * 760 + x) * 3
                return pixels[offset:offset + 3]

            toolbar = pixel(520, 38)
            accent = bytes.fromhex("528ff1") * 380 + bytes.fromhex("cf4652") * 380
            assert pixels[:len(accent) * 2] == accent * 2
            assert pixel(86, 36) != toolbar
            assert pixel(86, 37) == toolbar
            for x in (190, 300, 404, 510):
                assert pixel(x, 36) == toolbar
            assert pixel(295, 118) == bytes.fromhex("8bb7ff")
            assert pixel(750, 423) == bytes.fromhex("181f29")
            assert pixel(750, 424) == bytes.fromhex("3d5068")
        instance_action(win, 168)
        reveal = Path(env["BLINK603_TEST_OPENED"])
        wait_for(reveal.is_file, "filtered selection did not open its folder")
        assert Path(unquote(urlsplit(reveal.read_text().strip()).path)) == second
        reveal.unlink()
        key(win, "ctrl+f", "ctrl+a")
        type_text("no matching instance")
        key(win, "Return")
        delete_action(win)
        assert not xdo("search", "--onlyvisible", "--name", "^Delete Instance$", check=False)
        instance_action(win, 168)
        assert not reveal.exists()
        key(win, "Escape")
        key(win, "ctrl+f", "Escape")
        xdo("windowsize", "--sync", win, "870", "514")

        key(win, "Home")
        click(win, 34, 502)
        key(win, "Escape")
        click(win, 100, 473)
        assert not reveal.exists()
        key(win, "shift+F10", "Down", "Return")
        wait_for(reveal.is_file, "Open Folder did not hand off the selected instance")
        assert Path(unquote(urlsplit(reveal.read_text().strip()).path)) == first
        verify_offline_settings(win, first, second, disk_a)

        key(win, "Home", "F2")
        naming = window("Blink603 Instance Settings")
        assert window("Blink603 Instances") == win
        xdo("windowfocus", naming)
        type_text("BeOS A old")
        key(naming, "shift+Left", "shift+Left", "shift+Left", "ctrl+c", "ctrl+x", "ctrl+v")
        key(naming, "shift+Left", "shift+Left", "shift+Left")
        type_text("renamed")
        key(naming, "Return")
        wait_for(lambda: (first / "name").read_text().strip() == "BeOS A renamed", "rename")
        key(win, "Escape")
        assert proc.wait(timeout=5) == 0

    with manager() as proc:
        win = window("Blink603 Instances")
        key(win, "Home", "Return")
        guest = window("BeOS A renamed - Blink603")
        duplicate = subprocess.run([binary, "-instance", str(first)], env=env, cwd=work,
                                   capture_output=True, timeout=5)
        assert duplicate.returncode != 0 and b"already running" in duplicate.stderr

        # Provide a minimal, synthetic installer to select through the fallback picker.
        tools_dir = data_home / "blink603" / "guest-tools"
        tools_image = bytearray(19 * 2048)
        pvd = memoryview(tools_image)[16 * 2048:17 * 2048]
        pvd[:7] = b"\x01CD001\x01"
        pvd[40:72] = b"BLINK603_TOOLS".ljust(32)
        struct.pack_into("<I", pvd, 80, 19)
        struct.pack_into(">I", pvd, 84, 19)
        pvd[128:132] = b"\x00\x08\x08\x00"
        pvd[156] = 34
        struct.pack_into("<I", pvd, 158, 18)
        struct.pack_into(">I", pvd, 162, 18)
        struct.pack_into("<I", pvd, 166, 2048)
        struct.pack_into(">I", pvd, 170, 2048)
        pvd[181] = 2
        tools_image[17 * 2048:17 * 2048 + 7] = b"\xffCD001\x01"
        (first / "invalid.iso").write_bytes(b"Not a Guest Tools disc")
        installer = first / "tools.iso"
        installer.write_bytes(tools_image)
        # Xvfb has no window manager to raise the guest over the instance manager.
        xdo("windowraise", guest, "windowmove", guest, "10", "10")

        config_before_appearance = (first / "bebox.cfg").read_bytes()
        for name_after in ("Running BeOS", "BeOS A renamed"):
            key(guest, "F4", "Down", "Return")
            settings = window("Blink603 Instance Settings")
            click(settings, 80, 34)  # General
            key(settings, "ctrl+a")
            type_text(name_after)
            key(settings, "Return")
            assert window(f"{name_after} - Blink603") == guest
        assert (first / "bebox.cfg").read_bytes() == config_before_appearance
        assert not (first / "bebox.cfg.pending").exists()

        def open_install_dialog():
            dialogs = xdo("search", "--onlyvisible", "--name", "^Install Guest Tools$", check=False)
            if dialogs:
                return dialogs.splitlines()[0]
            key(guest, "F4", "Up", "Right", "Return")
            return None

        install = wait_for(open_install_dialog, "Install Guest Tools did not offer a local installer")
        key(install, "Escape")
        assert not (first / "guest-tools").exists()
        install = wait_for(open_install_dialog, "Install Guest Tools did not reopen")
        key(install, "Left", "Return")
        key(window("Choose a CD image"), "End", "Up", "Return")
        install = window("Install Guest Tools")
        assert not (first / "guest-tools").exists()
        key(install, "Left", "Return")
        key(window("Choose a CD image"), "End", "Return")
        connected = window("Guest Tools Disc Inserted")
        pinned = wait_for(lambda: next((first / "guest-tools").glob("*.iso"), None), "Guest Tools was not pinned")
        assert pinned.read_bytes() == tools_image
        assert (tools_dir / "Blink603-Guest-Tools.iso").read_bytes() == tools_image
        key(connected, "Return")
        key(guest, "F4", "Up", "Right", "Return")
        key(window("Guest Tools Disc"), "Right", "Return")
        key(window("Install Guest Tools"), "Left", "Return")
        key(window("Guest Tools Disc Inserted"), "Return")

        def checkpoint_closed():
            with (first / ".run.lock").open("rb") as lock:
                try:
                    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    return True
                except BlockingIOError:
                    return False

        def suspend(guest):
            key(guest, "F4", "Down", "Down", "Return")
            checkpoint = first / "bebox.sav"
            wait_for(checkpoint.is_file, "suspend did not save in the instance")
            wait_for(lambda: not xdo("search", "--onlyvisible", "--name",
                                      "^BeOS A renamed - Blink603$", check=False), "guest did not close")
            wait_for(checkpoint_closed, "guest did not release the instance lock")

        # A directory at the checkpoint path forces the final rename to fail.
        blocked_checkpoint = first / "bebox.sav"
        blocked_checkpoint.mkdir()
        marker = blocked_checkpoint / "keep"
        marker.write_bytes(b"existing data")
        key(guest, "F4", "Down", "Down", "Return")
        failure = window("Could not suspend Blink603")
        assert window("BeOS A renamed - Blink603") == guest
        assert marker.read_bytes() == b"existing data"
        marker.unlink()
        blocked_checkpoint.rmdir()
        key(failure, "Right", "Return")
        wait_for(blocked_checkpoint.is_file, "retry did not publish the checkpoint")
        wait_for(lambda: not xdo("search", "--onlyvisible", "--name",
                                  "^BeOS A renamed - Blink603$", check=False), "guest did not close")
        assert not (second / "bebox.sav").exists()
        wait_for(checkpoint_closed, "guest did not release the instance lock after retry")
        wait_for(lambda: xdo("getwindowfocus", check=False) == win,
                 "the manager did not regain focus after suspend")
        key(win, "ctrl+e")
        settings = window("Blink603 Instance Settings")
        click(settings, 80, 106)  # Runtime
        key(settings, "Down", "Down", "Left", "Down", "Return")
        wait_for(lambda: "volume = 90" in (first / "bebox.cfg").read_text(), "suspended runtime save")
        assert (first / "bebox.sav").is_file()
        pinned.unlink()
        key(win, "Return")
        guest = window("BeOS A renamed - Blink603")
        assert pinned.read_bytes() == tools_image
        wait_for(lambda: not (first / "bebox.sav").exists(), "resume did not consume its checkpoint")
        suspend(guest)
        log = (first / "run.log").read_text(errors="replace")
        assert "resumed native checkpoint bebox.sav" in log
        assert "ram 48 MB" in log
        instance_action(win, 245)
        opened_log = Path(env["BLINK603_TEST_OPENED"])
        wait_for(lambda: opened_log.exists() and
                 unquote(urlsplit(opened_log.read_text().strip()).path) == str(first / "run.log"),
                 "Open Run Log did not open the instance log")

        checkpoint = first / "bebox.sav"
        intact = checkpoint.read_bytes()
        checkpoint.write_bytes(intact[:-1])
        key(win, "Return")
        recovery = window("Could not resume instance")
        assert not xdo("search", "--onlyvisible", "--name",
                       "^BeOS A renamed - Blink603$", check=False)
        assert checkpoint.read_bytes() == intact[:-1]
        key(recovery, "Right", "Return")
        confirmation = window(r"Start from power off\?")
        key(confirmation, "Escape")
        assert checkpoint.read_bytes() == intact[:-1]

        checkpoint.write_bytes(intact)
        key(win, "Return")
        guest = window("BeOS A renamed - Blink603")
        wait_for(lambda: not checkpoint.exists(), "retry did not consume its checkpoint")
        suspend(guest)
        assert (first / "bebox_nvram.bin").is_file()
        assert not (second / "bebox_nvram.bin").exists()
        key(win, "Escape")
        assert proc.wait(timeout=5) == 0

    portable = root / "Portable Library"
    portable.mkdir()
    moved = portable / "BeOS R4.5.2"
    first.rename(moved)
    with manager() as proc:
        win = window("Blink603 Instances")
        library_action(win, 514, 41)
        picker = window("Choose Instance Library")
        key(picker, "Home", "Return")
        click(picker, 510, 370)
        assert window("Blink603 Instances") == win
        key(win, "Escape")
        assert proc.wait(timeout=5) == 0

    with manager() as proc:
        win = window("Blink603 Instances")
        key(win, "Return")
        guest = window("BeOS A renamed - Blink603")
        wait_for(lambda: not (moved / "bebox.sav").exists(), "checkpoint did not resume after moving")
        guest_pid = int(xdo("getwindowpid", guest))
        proc.terminate()
        assert proc.wait(timeout=8) == 0
        assert not Path(f"/proc/{guest_pid}").exists()
        assert "resumed native checkpoint bebox.sav" in (moved / "run.log").read_text(errors="replace")

    env["BEBOX_INSTANCES_DIR"] = str(root)
    with manager() as proc:
        win = window("Blink603 Instances")
        key(win, "End", "Return")
        guest = window("BeOS B - Blink603")
        guest_pid = int(xdo("getwindowpid", guest))
        delete_action(win)
        assert not xdo("search", "--onlyvisible", "--name", "^Delete Instance$", check=False)
        assert second.is_dir()
        proc.terminate()
        assert proc.wait(timeout=8) == 0
        assert not Path(f"/proc/{guest_pid}").exists()

    disposable = root / "delete-me"
    disposable.mkdir()
    (disposable / "name").write_text("Disposable VM\n")
    external = work / "external media"
    external.mkdir()
    original = external / "disk.img"
    original.write_bytes(b"keep external disk")
    (disposable / "bebox.cfg").write_text(f'scsi0 = "{original}"\n')
    (disposable / "bebox.sav").write_bytes(b"temporary checkpoint")
    (disposable / "media").symlink_to(external, target_is_directory=True)
    (disposable / "snapshots").mkdir()
    (disposable / "snapshots" / "frame.bmp").write_bytes(b"temporary screenshot")
    with manager() as proc:
        win = window("Blink603 Instances")
        key(win, "End")
        delete_action(win)
        confirmation = window("Delete Instance")
        key(confirmation, "Return")
        assert (disposable / "bebox.sav").is_file()
        with (disposable / ".run.lock").open("wb") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            delete_action(win)
            confirmation = window("Delete Instance")
            key(confirmation, "Right", "Return")
            wait_for(lambda: not xdo("search", "--onlyvisible", "--name", "^Delete Instance$", check=False),
                     "locked deletion did not return to manager")
            assert (disposable / "bebox.sav").is_file()
        delete_action(win)
        confirmation = window("Delete Instance")
        key(confirmation, "Right", "Return")
        wait_for(lambda: not disposable.exists(), "confirmed removal did not delete the instance")
        assert not list(root.glob(".delete-*"))
        assert original.read_bytes() == b"keep external disk"
        assert disk_b.is_file()
        assert (moved / "bebox.cfg").is_file()

        installer = work / "installer.iso"
        installer.symlink_to(image)
        key(win, "ctrl+n")
        setup = window("New Blink603")
        xdo("windowfocus", setup)
        click(setup, 135, 206)
        next_wizard_page(setup, 1)
        type_text(installer)
        next_wizard_page(setup, 2)
        click(setup, 145, 121)  # Explicitly select the saved ROM
        click(setup, 240, 309)  # S3
        click(setup, 240, 349)  # 2 TMUs
        next_wizard_page(setup, 3)
        click(setup, 300, 105)
        key(setup, "ctrl+a")
        type_text("S3 setup")
        created = submit_setup(setup, 370, 437, lambda: next((d for d in root.glob("instance-*")
                                                            if (d / "name").is_file() and
                                                            (d / "name").read_text().strip() == "S3 setup"), None),
                               "S3 setup did not save the instance")
        settings = (created / "bebox.cfg").read_text()
        assert "s3 = yes\n" in settings and "bbvideo = no\n" in settings
        assert "voodoo = yes\n" in settings and "voodoo1tmu = no\n" in settings
        assert f'rom = "{firmware.resolve()}"\n' in settings

        key(win, "ctrl+comma")
        preferences = window("Blink603 Preferences")
        click(preferences, 60, 212)
        key(preferences, "Escape")
        assert rom_preference.read_text() == f"{firmware.resolve()}\n"
        key(win, "ctrl+comma")
        preferences = window("Blink603 Preferences")
        click(preferences, 60, 212)
        click(preferences, 537, 212)
        wait_for(lambda: not rom_preference.exists(), "firmware preference was not cleared")
        assert f'rom = "{firmware.resolve()}"\n' in (created / "bebox.cfg").read_text()

        verify_nested_close(win, proc)


def interrupted(_signum, _frame):
    raise KeyboardInterrupt


def check_bundled_guest_tools(binary, work, env):
    """Insert the packaged disc from a working directory outside the archive."""
    tools = binary.parent.parent / "share" / "blink603" / "guest-tools"
    iso = tools / "Blink603-Guest-Tools.iso"
    manifest = dict(line.split("=", 1) for line in (tools / "manifest.txt").read_text().splitlines())
    probe = work / "instance"
    probe.mkdir()
    (probe / "name").write_text("Bundled Guest Tools\n")
    (probe / "probe.rom").write_bytes(bytes(256) + bytes.fromhex("48000000"))
    (probe / "bebox.cfg").write_text("romdump = probe.rom\nnosound = yes\nscsi3 = empty-cd\n")
    env["DBUS_SESSION_BUS_ADDRESS"] = "disabled:"

    def xdo(*args):
        return subprocess.run(["xdotool", *args], env=env, text=True,
                              capture_output=True, timeout=5)

    def window(title, child):
        deadline = time.monotonic() + 10
        while child.poll() is None and time.monotonic() < deadline:
            found = xdo("search", "--onlyvisible", "--name", f"^{title}$").stdout.splitlines()
            if found:
                return found[0]
            time.sleep(0.05)
        raise AssertionError(f"{title} did not appear")

    def key(win, *keys):
        xdo("windowfocus", win, "key", "--delay", "120", *keys).check_returncode()

    with (work / "guest.log").open("wb") as log, subprocess.Popen(
            [binary, "-instance", probe], cwd=work, env=env, stdout=log,
            stderr=subprocess.STDOUT) as guest:
        try:
            win = window("Bundled Guest Tools - Blink603", guest)
            key(win, "F4", "Up", "Right", "Return")
            install = window("Install Guest Tools", guest)
            key(install, "Left", "Return")
            window("Guest Tools Disc Inserted", guest)
            pinned = probe / "guest-tools" / f"{manifest['sha256']}.iso"
            assert pinned.read_bytes() == iso.read_bytes()
            assert not (Path(env["XDG_DATA_HOME"]) / "blink603" / "guest-tools").exists()
        finally:
            stop_child(guest)


if __name__ == "__main__":
    binary = Path(sys.argv[1]).resolve()
    offline = sys.argv[2] == "--offline"
    bundled = sys.argv[2] == "--bundled-guest-tools"
    source = None if bundled else Path(sys.argv[3] if offline else sys.argv[2]).resolve()
    if ((source is not None and not source.is_file()) or
            not all(shutil.which(tool) for tool in ("Xvfb", "xauth", "xdotool"))):
        sys.exit(77)
    signal.signal(signal.SIGTERM, interrupted)
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        image = source
        if offline:
            image = work / "synthetic.img"
            subprocess.run([source, "--write-boot-image", image], check=True, timeout=10)
        with virtual_display(work) as (display, authority):
            os.environ["XAUTHORITY"] = str(authority)
            opener = work / "xdg-open"
            opener.write_text('#!/bin/sh\nprintf "%s\\n" "$1" > "$BLINK603_TEST_OPENED"\n')
            opener.chmod(0o700)
            env = dict(os.environ, DISPLAY=display, XAUTHORITY=str(authority),
                       SDL_VIDEO_DRIVER="x11", SDL_AUDIO_DRIVER="dummy",
                       XDG_DATA_HOME=str(work / "data"),
                       XDG_CONFIG_HOME=str(work / "config"),
                       BLINK603_TEST_OPENED=str(work / "opened-folder"),
                       PATH=f"{work}{os.pathsep}{os.environ['PATH']}")
            env.pop("BEBOX_INSTANCES_DIR", None)
            try:
                if bundled:
                    check_bundled_guest_tools(binary, work, env)
                else:
                    exercise(binary, image, work, env, offline=offline)
            except Exception:
                logs = [work / "manager.log", work / "guest.log", *Path(env["XDG_DATA_HOME"]).rglob("run.log")]
                for log in logs:
                    if log.is_file():
                        print(log.name, log.read_text(errors="replace")[-4000:], file=sys.stderr)
                raise
