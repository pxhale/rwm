#!/usr/bin/env python3
"""Exercise the actual key grabs and terminal launch on an isolated X server."""

import ctypes
import os
from pathlib import Path
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parent.parent


# Helper: poll until predicate passes or fail with a timeout.
def wait_for(predicate, description):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(0.05)
    raise AssertionError(f"timed out waiting for {description}")


def main():
    x11 = ctypes.CDLL("libX11.so.6")
    xtest = ctypes.CDLL("libXtst.so.6")
    x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
    x11.XOpenDisplay.restype = ctypes.c_void_p
    x11.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
    x11.XKeysymToKeycode.restype = ctypes.c_ubyte
    x11.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
    x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
    x11.XkbLockModifiers.argtypes = [
        ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_uint
    ]
    xtest.XTestFakeKeyEvent.argtypes = [
        ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong
    ]

    with tempfile.TemporaryDirectory(prefix="rwm-test-") as directory:
        temp = Path(directory)
        result = temp / "terminal-arguments"
        terminal = temp / "kitty"
        terminal.write_text(
            '#!/bin/sh\nprintf "%s\\n" "$DISPLAY" "$@" >> "$RWM_TEST_OUTPUT"\n'
        )
        terminal.chmod(0o755)
        with tempfile.TemporaryFile(mode="w+") as errors:
            server = subprocess.Popen(
                ["Xvfb", "-displayfd", "1", "-screen", "0", "800x600x24",
                 "-nolisten", "tcp"],
                stdout=subprocess.PIPE,
                text=True,
            )
            wm = None
            display = None
            try:
                number = server.stdout.readline().strip()
                if not number.isdigit():
                    raise RuntimeError("Xvfb failed to provide a display number")
                display_name = f":{number}"
                env = os.environ.copy()
                env.update(
                    DISPLAY=display_name,
                    PATH=directory,
                    RWM_TEST_OUTPUT=str(result),
                    WAYLAND_DISPLAY="wayland-test",
                )
                display = x11.XOpenDisplay(display_name.encode())
                if not display:
                    raise RuntimeError("cannot connect to test display")
                wm = subprocess.Popen([str(ROOT / "rwm")], env=env, stderr=errors)

                        # Helper: synthesize key press/release events via XTest.
                def press(*symbols):
                    for symbol, down in [(s, 1) for s in symbols] + [
                        (s, 0) for s in reversed(symbols)
                    ]:
                        keycode = x11.XKeysymToKeycode(display, symbol)
                        if not keycode or not xtest.XTestFakeKeyEvent(
                            display, keycode, down, 0
                        ):
                            raise RuntimeError("cannot synthesize test key")
                    x11.XSync(display, 0)

                # Retry until startup has installed the passive grab (race-safe).
                # Helper: press shortcut and check whether terminal wrapper logged args.
                def launch_received():
                    if wm.poll() is not None:
                        raise RuntimeError("rwm exited before the shortcut was ready")
                    press(0xFFEB, 0xFF0D)  # Super+Return
                    return result.exists() and result.stat().st_size > 0

                wait_for(launch_received, "terminal launch")
                wait_for(lambda: len(result.read_text().splitlines()) >= 3,
                         "terminal arguments")
                assert result.read_text().splitlines()[:3] == [
                    display_name, "-o", "linux_display_server=x11"
                ], "terminal command or display was incorrect"

                # The binding should also work with Caps Lock enabled.
                assert x11.XkbLockModifiers(display, 0x0100, 2, 2)
                x11.XSync(display, 0)
                previous = len(result.read_text().splitlines())
                press(0xFFEB, 0xFF0D)
                wait_for(lambda: len(result.read_text().splitlines()) >= previous + 3,
                         "terminal launch with Caps Lock")

                # A missing executable should be reported without stopping rwm.
                terminal.unlink()
                press(0xFFEB, 0xFF0D)

                # Helper: detect logged exec failure for missing terminal binary.
                def missing_reported():
                    errors.seek(0)
                    return "rwm: cannot execute terminal" in errors.read()

                wait_for(missing_reported, "missing terminal error")
                assert wm.poll() is None, "rwm exited after a failed launch"
                press(0xFFEB, 0xFFE1, 0x65)  # Super+Shift+E
                assert wm.wait(timeout=5) == 0, "quit shortcut failed"
                print("X11 terminal shortcut tests passed")
            finally:
                if wm is not None and wm.poll() is None:
                    wm.terminate()
                    wm.wait(timeout=5)
                if display:
                    x11.XCloseDisplay(display)
                server.terminate()
                server.wait(timeout=5)
                server.stdout.close()


if __name__ == "__main__":
    main()
