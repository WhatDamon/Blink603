#!/usr/bin/env python3
"""Exercise the SDL3 native picker through the real wizard and preferences."""

import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time

from hardware_settings_test import stop_child, virtual_display
from instance_manager_test import request_window_close


ZENITY = """#!/bin/sh
if [ "$1" = "--version" ]; then
    printf '%s\n' '3.44.0'
    exit 0
fi
printf '%s\\n' "$@" > "$PICKER_TEST_DIR/arguments"
case "$(cat "$PICKER_TEST_DIR/mode")" in
    error) exit 2 ;;
    cancel) exit 1 ;;
    delayed)
        for i in $(seq 1 80); do
            [ ! -f "$PICKER_TEST_DIR/release" ] || break
            sleep 0.05
        done
        touch "$PICKER_TEST_DIR/replied"
        ;;
esac
cat "$PICKER_TEST_DIR/selection"
"""


def exercise(binary, work, display, authority):
    helper = work / "zenity"
    helper.write_text(ZENITY)
    helper.chmod(0o700)
    args = work / "arguments"
    mode = work / "mode"
    selection = work / "selection"
    config = work / "config"
    rom_preference = config / "blink603" / "rom-directory"
    firmware = work / "firmware"
    firmware.mkdir()
    (firmware / "bootnub.rom").write_bytes(bytes(0x4000))
    (firmware / "bootmain.rom").write_bytes(b"SDL picker fixture")
    image = work / "drive.img"
    image.write_bytes(b"SDL picker fixture")
    env = dict(os.environ, DISPLAY=display, XAUTHORITY=str(authority),
               SDL_VIDEO_DRIVER="x11", SDL_AUDIO_DRIVER="dummy",
               SDL_FILE_DIALOG_DRIVER="zenity",
               DBUS_SESSION_BUS_ADDRESS="disabled:",
               XDG_DATA_HOME=str(work / "data"), XDG_CONFIG_HOME=str(config),
               PICKER_TEST_DIR=str(work), PATH=f"{work}{os.pathsep}{os.environ['PATH']}")
    env.pop("BEBOX_INSTANCES_DIR", None)

    def xdo(*command, check=True):
        return subprocess.run(["xdotool", *command], env=env, check=check, text=True,
                              capture_output=True, timeout=5).stdout.strip()

    def wait_for(predicate, message):
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            if value := predicate():
                return value
            time.sleep(0.05)
        raise AssertionError(message)

    def find(title):
        return xdo("search", "--onlyvisible", "--name", f"^{title}$", check=False).splitlines()

    def window(title):
        return wait_for(lambda: find(title), title)[0]

    def key(win, *keys):
        xdo("windowfocus", win, "key", "--delay", "120", *keys)

    def click(win, x, y):
        xdo("windowfocus", win, "mousemove", "--window", win, str(x), str(y),
            "sleep", "0.12", "click", "1")

    def start_picker(win, response, path, x, y):
        args.unlink(missing_ok=True)
        mode.write_text(response)
        selection.write_text(f"{path}\n")
        click(win, x, y)
        wait_for(args.exists, "SDL3 did not launch the native picker")
        return args.read_text().splitlines()

    log = work / "manager.log"
    with log.open("w") as stream, subprocess.Popen(
            [binary], cwd=work, env=env, stdout=stream, stderr=subprocess.STDOUT) as manager:
        try:
            root = window("Blink603 Instances")
            key(root, "ctrl+comma")
            preferences = window("Blink603 Preferences")
            flags = start_picker(preferences, "selected", firmware, 527, 57)
            assert "--directory" in flags and "--attach" in flags, flags
            assert int(flags[flags.index("--attach") + 1], 0) == int(preferences)
            click(preferences, 537, 212)
            wait_for(rom_preference.exists, "native folder selection was not saved")
            assert rom_preference.read_text().strip() == str(firmware)

            key(root, "ctrl+comma")
            preferences = window("Blink603 Preferences")
            start_picker(preferences, "cancel", work, 527, 57)
            click(preferences, 537, 212)
            wait_for(lambda: not find("Blink603 Preferences"), "cancel trapped the preferences")
            assert rom_preference.read_text().strip() == str(firmware)

            key(root, "ctrl+comma")
            preferences = window("Blink603 Preferences")
            start_picker(preferences, "error", work, 527, 57)
            key(window("Choose BeBox Firmware Folder"), "Escape")
            key(preferences, "Escape")

            key(root, "ctrl+n")
            setup = window("New Blink603")
            click(setup, 530, 437)
            window("New Blink603 - Media")
            flags = start_picker(setup, "delayed", image, 565, 120)
            assert "--directory" not in flags and "--multiple" not in flags, flags
            request_window_close(display, setup)
            wait_for(lambda: not find("New Blink603 - Media"), "native dialog trapped the closing wizard")
            (work / "release").touch()
            wait_for((work / "replied").exists, "late native response did not arrive")

            key(root, "ctrl+comma")
            preferences = window("Blink603 Preferences")
            start_picker(preferences, "selected", image, 527, 57)
            click(preferences, 537, 212)
            wait_for(lambda: not find("Blink603 Preferences"), "invalid folder trapped the preferences")
            assert rom_preference.read_text().strip() == str(firmware)
            key(root, "Escape")
            assert manager.wait(timeout=5) == 0
        finally:
            (work / "release").touch()
            stop_child(manager)


def interrupted(_signum, _frame):
    raise KeyboardInterrupt


if __name__ == "__main__":
    binary = Path(sys.argv[1]).resolve()
    if not all(shutil.which(tool) for tool in ("Xvfb", "xauth", "xdotool")):
        sys.exit(77)
    signal.signal(signal.SIGTERM, interrupted)
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        with virtual_display(work) as (display, authority):
            os.environ["XAUTHORITY"] = str(authority)
            exercise(binary, work, display, authority)
