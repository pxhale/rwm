#!/usr/bin/env python3
"""Exercise two monitor geometries and hotplug using a test-only RandR provider."""

import ctypes
import os
from pathlib import Path
import subprocess
import tempfile

from test_shortcut import ROOT, wait_for
class ConfigureEvent(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int), ("serial", ctypes.c_ulong),
        ("send_event", ctypes.c_int), ("display", ctypes.c_void_p),
        ("event", ctypes.c_ulong), ("window", ctypes.c_ulong),
        ("x", ctypes.c_int), ("y", ctypes.c_int), ("width", ctypes.c_int),
        ("height", ctypes.c_int), ("border_width", ctypes.c_int),
        ("above", ctypes.c_ulong), ("override_redirect", ctypes.c_int),
    ]


class ConfigureUnion(ctypes.Union):
    _fields_ = [("configure", ConfigureEvent), ("pad", ctypes.c_long * 24)]


class XError(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int), ("display", ctypes.c_void_p),
        ("resourceid", ctypes.c_ulong), ("serial", ctypes.c_ulong),
        ("error_code", ctypes.c_ubyte), ("request_code", ctypes.c_ubyte),
        ("minor_code", ctypes.c_ubyte),
    ]


# Entry point: verify RandR monitor layout handling and hotplug updates.
def main():
    with tempfile.TemporaryDirectory(prefix="rwm-monitors-test-") as directory:
        temp = Path(directory)
        provider = temp / "randr-mock.so"
        geometry_file = temp / "monitors"
        geometry_file.write_text("2\nLEFT 0 0 800 600\nRIGHT 800 0 800 600\n")
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fPIC",
                        "-shared", str(ROOT / "tests/randr_mock.c"), "-o", str(provider),
                        "-lX11"], check=True)
        x = ctypes.CDLL("libX11.so.6")
        xtest = ctypes.CDLL("libXtst.so.6")
        d, ul, ui = ctypes.c_void_p, ctypes.c_ulong, ctypes.c_uint
        x.XOpenDisplay.argtypes = [ctypes.c_char_p]
        x.XOpenDisplay.restype = d
        x.XDefaultRootWindow.argtypes = [d]
        x.XDefaultRootWindow.restype = ul
        x.XCreateSimpleWindow.argtypes = [d, ul, ctypes.c_int, ctypes.c_int, ui, ui, ui, ul, ul]
        x.XCreateSimpleWindow.restype = ul
        x.XMapWindow.argtypes = [d, ul]
        x.XSync.argtypes = [d, ctypes.c_int]
        x.XCloseDisplay.argtypes = [d]
        unexpected_errors = []
        error_handler_type = ctypes.CFUNCTYPE(ctypes.c_int, d, ctypes.POINTER(XError))

                # X error handler: ignore expected BadWindow races during bar teardown.
        def handle_error(_display, event):
            if event.contents.error_code != 3:  # A bar may disappear after XQueryTree.
                unexpected_errors.append(event.contents.error_code)
            return 0

        error_handler = error_handler_type(handle_error)
        x.XSetErrorHandler.argtypes = [error_handler_type]
        x.XSetErrorHandler(error_handler)
        x.XGetGeometry.argtypes = [
            d, ul, ctypes.POINTER(ul), ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(ui), ctypes.POINTER(ui), ctypes.POINTER(ui), ctypes.POINTER(ui)
        ]
        x.XQueryTree.argtypes = [d, ul, ctypes.POINTER(ul), ctypes.POINTER(ul),
                                 ctypes.POINTER(ctypes.POINTER(ul)), ctypes.POINTER(ui)]
        x.XFetchName.argtypes = [d, ul, ctypes.POINTER(ctypes.c_void_p)]
        x.XFree.argtypes = [ctypes.c_void_p]
        x.XGetInputFocus.argtypes = [d, ctypes.POINTER(ul), ctypes.POINTER(ctypes.c_int)]
        x.XKeysymToKeycode.argtypes = [d, ul]
        x.XKeysymToKeycode.restype = ctypes.c_ubyte
        x.XSendEvent.argtypes = [d, ul, ctypes.c_int, ctypes.c_long, ctypes.c_void_p]
        xtest.XTestFakeKeyEvent.argtypes = [d, ui, ctypes.c_int, ul]

        with tempfile.TemporaryFile(mode="w+") as errors:
            server = subprocess.Popen(
                ["Xvfb", "-displayfd", "1", "-screen", "0", "1600x600x24", "-nolisten", "tcp"],
                stdout=subprocess.PIPE, text=True,
            )
            wm = None
            display = None
            try:
                number = server.stdout.readline().strip()
                assert number.isdigit(), "Xvfb failed"
                env = os.environ.copy()
                env.update(DISPLAY=f":{number}", LD_PRELOAD=str(provider),
                           RWM_TEST_MONITORS=str(geometry_file))
                display = x.XOpenDisplay(env["DISPLAY"].encode())
                assert display
                root = x.XDefaultRootWindow(display)
                wm = subprocess.Popen([str(ROOT / "rwm")], env=env, stderr=errors)

                # Helper: list current rwm bar windows.
                def bars():
                    root_return, parent, count = ul(), ul(), ui()
                    children = ctypes.POINTER(ul)()
                    assert x.XQueryTree(display, root, ctypes.byref(root_return),
                                        ctypes.byref(parent), ctypes.byref(children),
                                        ctypes.byref(count))
                    found = []
                    for i in range(count.value):
                        name = ctypes.c_void_p()
                        if x.XFetchName(display, children[i], ctypes.byref(name)) and name.value:
                            if ctypes.string_at(name.value) == b"rwm bar":
                                found.append(children[i])
                            x.XFree(name)
                    if children:
                        x.XFree(children)
                    return found

                # Helper: read window geometry from X.
                def geometry(window):
                    parent = ul()
                    px, py = ctypes.c_int(), ctypes.c_int()
                    width, height, border, depth = ui(), ui(), ui(), ui()
                    assert x.XGetGeometry(display, window, ctypes.byref(parent), ctypes.byref(px),
                                          ctypes.byref(py), ctypes.byref(width), ctypes.byref(height),
                                          ctypes.byref(border), ctypes.byref(depth))
                    return px.value, py.value, width.value, height.value

                # Helper: return current input focus window.
                def focus():
                    window, revert = ul(), ctypes.c_int()
                    x.XGetInputFocus(display, ctypes.byref(window), ctypes.byref(revert))
                    return window.value

                # Helper: synthesize a key chord.
                def press(*keys):
                    for key, down in [(key, 1) for key in keys] + [
                        (key, 0) for key in reversed(keys)
                    ]:
                        assert xtest.XTestFakeKeyEvent(display, x.XKeysymToKeycode(display, key), down, 0)
                    x.XSync(display, 0)

                # Helper: send ConfigureNotify on root to trigger RandR refresh path.
                def reconfigure(width):
                    event = ConfigureUnion()
                    event.configure.type = 22
                    event.configure.display = display
                    event.configure.event = root
                    event.configure.window = root
                    event.configure.width = width
                    event.configure.height = 600
                    assert x.XSendEvent(display, root, 0, 1 << 17, ctypes.byref(event))
                    x.XSync(display, 0)

                wait_for(lambda: len(bars()) == 2, "two monitor bars")
                assert sorted(geometry(window)[0] for window in bars()) == [0, 800]
                first = x.XCreateSimpleWindow(display, root, 0, 0, 100, 100, 0, 0, 0)
                x.XMapWindow(display, first)
                x.XSync(display, 0)
                wait_for(lambda: geometry(first)[2] == 796, "left monitor tiling")
                press(0xFFEB, 0xFFE1, 0xFF53)  # move right to the empty monitor
                wait_for(lambda: geometry(first)[0] == 800, "moving to empty right monitor")
                press(0xFFEB, 0xFF51)  # focus the empty left monitor
                wait_for(lambda: focus() != first, "focus empty left monitor")
                second = x.XCreateSimpleWindow(display, root, 0, 0, 100, 100, 0, 0, 0)
                x.XMapWindow(display, second)
                x.XSync(display, 0)
                wait_for(lambda: geometry(second)[0] == 0 and geometry(second)[2] == 796,
                         "left workspace window")
                press(0xFFEB, 0xFF53)
                wait_for(lambda: focus() == first, "focus right monitor")
                geometry_file.write_text("1\nLEFT 0 0 1600 600\n")
                reconfigure(1599)
                wait_for(lambda: len(bars()) == 1, "monitor removal")
                wait_for(lambda: geometry(first)[0] < 0 and geometry(second)[2] == 1596,
                         "workspace transition after unplug")
                geometry_file.write_text("2\nLEFT 0 0 800 600\nRIGHT 800 0 800 600\n")
                reconfigure(1600)
                wait_for(lambda: len(bars()) == 2 and geometry(first)[0] == 800,
                         "monitor reconnection")
                press(0xFFEB, 0xFFE1, 0x65)
                assert wm.wait(timeout=5) == 0
                assert not unexpected_errors, f"unexpected X errors: {unexpected_errors}"
                print("multi-monitor and hotplug tests passed")
            finally:
                if wm and wm.poll() is None:
                    wm.terminate()
                    wm.wait(timeout=5)
                if display:
                    x.XCloseDisplay(display)
                server.terminate()
                server.wait(timeout=5)
                server.stdout.close()


if __name__ == "__main__":
    main()
