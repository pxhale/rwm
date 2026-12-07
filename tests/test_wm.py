#!/usr/bin/env python3
"""Exercise tiling, workspaces, floating, EWMH and launcher on Xvfb."""

import ctypes
import os
from pathlib import Path
import subprocess
import tempfile

from test_shortcut import ROOT, wait_for


# ctypes mirror of XClientMessageEvent data payload.
class ClientMessageData(ctypes.Union):
    _fields_ = [("l", ctypes.c_long * 5), ("pad", ctypes.c_byte * 20)]


class ClientMessage(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int), ("serial", ctypes.c_ulong),
        ("send_event", ctypes.c_int), ("display", ctypes.c_void_p),
        ("window", ctypes.c_ulong), ("message_type", ctypes.c_ulong),
        ("format", ctypes.c_int), ("data", ClientMessageData),
    ]


# Minimal XEvent union carrying only the members tests need.
class Event(ctypes.Union):
    _fields_ = [("client", ClientMessage), ("pad", ctypes.c_long * 24)]

class Aspect(ctypes.Structure):
    _fields_ = [("x", ctypes.c_int), ("y", ctypes.c_int)]

# ctypes mirror of XSizeHints used to test resize constraints.
class SizeHints(ctypes.Structure):
    _fields_ = [
        ("flags", ctypes.c_long), ("x", ctypes.c_int), ("y", ctypes.c_int),
        ("width", ctypes.c_int), ("height", ctypes.c_int),
        ("min_width", ctypes.c_int), ("min_height", ctypes.c_int),
        ("max_width", ctypes.c_int), ("max_height", ctypes.c_int),
        ("width_inc", ctypes.c_int), ("height_inc", ctypes.c_int),
        ("min_aspect", Aspect), ("max_aspect", Aspect),
        ("base_width", ctypes.c_int), ("base_height", ctypes.c_int),
        ("win_gravity", ctypes.c_int),
    ]

# ctypes mirror of XWindowAttributes for map-state checks.
class WindowAttributes(ctypes.Structure):
    _fields_ = [
        ("x", ctypes.c_int), ("y", ctypes.c_int), ("width", ctypes.c_int),
        ("height", ctypes.c_int), ("border_width", ctypes.c_int), ("depth", ctypes.c_int),
        ("visual", ctypes.c_void_p), ("root", ctypes.c_ulong), ("class_", ctypes.c_int),
        ("bit_gravity", ctypes.c_int), ("win_gravity", ctypes.c_int),
        ("backing_store", ctypes.c_int), ("backing_planes", ctypes.c_ulong),
        ("backing_pixel", ctypes.c_ulong), ("save_under", ctypes.c_int),
        ("colormap", ctypes.c_ulong), ("map_installed", ctypes.c_int),
        ("map_state", ctypes.c_int), ("all_event_masks", ctypes.c_long),
        ("your_event_mask", ctypes.c_long), ("do_not_propagate_mask", ctypes.c_long),
        ("override_redirect", ctypes.c_int), ("screen", ctypes.c_void_p),
    ]


# Entry point: run the WM integration scenario against a nested Xvfb.
def main():
    x = ctypes.CDLL("libX11.so.6")
    xtest = ctypes.CDLL("libXtst.so.6")
    d = ctypes.c_void_p
    ul = ctypes.c_ulong
    ui = ctypes.c_uint
    ip = ctypes.POINTER(ctypes.c_int)
    up = ctypes.POINTER(ui)
    x.XOpenDisplay.argtypes = [ctypes.c_char_p]
    x.XOpenDisplay.restype = d
    x.XDefaultRootWindow.argtypes = [d]
    x.XDefaultRootWindow.restype = ul
    x.XCreateSimpleWindow.argtypes = [d, ul, ctypes.c_int, ctypes.c_int, ui, ui, ui, ul, ul]
    x.XCreateSimpleWindow.restype = ul
    x.XCreateWindow.argtypes = [d, ul, ctypes.c_int, ctypes.c_int, ui, ui, ui,
                                ctypes.c_int, ui, d, ul, d]
    x.XCreateWindow.restype = ul
    x.XGetWindowAttributes.argtypes = [d, ul, ctypes.POINTER(WindowAttributes)]
    x.XMapWindow.argtypes = [d, ul]
    x.XDestroyWindow.argtypes = [d, ul]
    x.XMoveResizeWindow.argtypes = [d, ul, ctypes.c_int, ctypes.c_int, ui, ui]
    x.XSync.argtypes = [d, ctypes.c_int]
    x.XCloseDisplay.argtypes = [d]
    x.XGetGeometry.argtypes = [d, ul, ctypes.POINTER(ul), ip, ip, up, up, up, up]
    x.XGetInputFocus.argtypes = [d, ctypes.POINTER(ul), ip]
    x.XPending.argtypes = [d]
    x.XNextEvent.argtypes = [d, ctypes.POINTER(Event)]
    x.XSetWMProtocols.argtypes = [d, ul, ctypes.POINTER(ul), ctypes.c_int]
    x.XSetWMNormalHints.argtypes = [d, ul, ctypes.POINTER(SizeHints)]
    x.XKeysymToKeycode.argtypes = [d, ul]
    x.XKeysymToKeycode.restype = ctypes.c_ubyte
    x.XInternAtom.argtypes = [d, ctypes.c_char_p, ctypes.c_int]
    x.XInternAtom.restype = ul
    x.XGetWindowProperty.argtypes = [
        d, ul, ul, ctypes.c_long, ctypes.c_long, ctypes.c_int, ul,
        ctypes.POINTER(ul), ip, ctypes.POINTER(ul), ctypes.POINTER(ul),
        ctypes.POINTER(ctypes.c_void_p),
    ]
    x.XSendEvent.argtypes = [d, ul, ctypes.c_int, ctypes.c_long, ctypes.POINTER(Event)]
    x.XQueryTree.argtypes = [d, ul, ctypes.POINTER(ul), ctypes.POINTER(ul),
                             ctypes.POINTER(ctypes.POINTER(ul)), up]
    x.XFetchName.argtypes = [d, ul, ctypes.POINTER(ctypes.c_void_p)]
    x.XFree.argtypes = [ctypes.c_void_p]
    xtest.XTestFakeKeyEvent.argtypes = [d, ui, ctypes.c_int, ul]
    xtest.XTestFakeButtonEvent.argtypes = [d, ui, ctypes.c_int, ul]
    xtest.XTestFakeMotionEvent.argtypes = [d, ctypes.c_int, ctypes.c_int, ctypes.c_int, ul]

    with tempfile.TemporaryDirectory(prefix="rwm-wm-test-") as directory:
        temp = Path(directory)
        applications = temp / "data" / "applications"
        applications.mkdir(parents=True)
        (temp / "empty").mkdir()
        launched = temp / "launched"
        executable = temp / "demo-app"
        executable.write_text('#!/bin/sh\nprintf "%s\\n%s\\n" "$DISPLAY" "$GDK_BACKEND" > "$RWM_LAUNCHED"\n')
        executable.chmod(0o755)
        (applications / "demo.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=Demo Application\n"
            f"Exec={executable}\nTerminal=false\n"
        )
        env = os.environ.copy()
        env.update(XDG_DATA_HOME=str(temp / "data"), XDG_DATA_DIRS=str(temp / "empty"),
                   XDG_CURRENT_DESKTOP="rwm", RWM_LAUNCHED=str(launched),
                   WAYLAND_DISPLAY="wayland-test")
        with tempfile.TemporaryFile(mode="w+") as errors:
            server = subprocess.Popen(
                ["Xvfb", "-displayfd", "1", "-screen", "0", "800x600x24", "-nolisten", "tcp"],
                stdout=subprocess.PIPE, text=True,
            )
            wm = None
            display = None
            try:
                number = server.stdout.readline().strip()
                if not number.isdigit():
                    raise RuntimeError("Xvfb failed to provide a display")
                env["DISPLAY"] = f":{number}"
                display = x.XOpenDisplay(env["DISPLAY"].encode())
                if not display:
                    raise RuntimeError("cannot connect to test display")
                root = x.XDefaultRootWindow(display)
                existing = x.XCreateSimpleWindow(display, root, 20, 30, 200, 150, 0, 0, 0)
                x.XMapWindow(display, existing)
                x.XSync(display, 0)
                wm = subprocess.Popen([str(ROOT / "rwm")], env=env, stderr=errors)

                                # Helper: read current x/y/width/height/border for a window.
                def geometry(window):
                    parent = ul()
                    px, py = ctypes.c_int(), ctypes.c_int()
                    width, height, border, depth = ui(), ui(), ui(), ui()
                    if not x.XGetGeometry(display, window, ctypes.byref(parent), ctypes.byref(px),
                                          ctypes.byref(py), ctypes.byref(width), ctypes.byref(height),
                                          ctypes.byref(border), ctypes.byref(depth)):
                        raise RuntimeError("cannot query geometry")
                    return px.value, py.value, width.value, height.value, border.value

                                # Helper: list top-level window names visible to the test.
                def names():
                    root_return, parent = ul(), ul()
                    children = ctypes.POINTER(ul)()
                    count = ui()
                    if not x.XQueryTree(display, root, ctypes.byref(root_return),
                                        ctypes.byref(parent), ctypes.byref(children),
                                        ctypes.byref(count)):
                        raise RuntimeError("cannot query windows")
                    found = []
                    for i in range(count.value):
                        name = ctypes.c_void_p()
                        if x.XFetchName(display, children[i], ctypes.byref(name)) and name.value:
                            found.append(ctypes.string_at(name.value).decode(errors="replace"))
                            x.XFree(name)
                    if children:
                        x.XFree(children)
                    return found

                                # Helper: synthesize a key chord (press then release in reverse).
                def press(*symbols):
                    for symbol, down in [(s, 1) for s in symbols] + [
                        (s, 0) for s in reversed(symbols)
                    ]:
                        code = x.XKeysymToKeycode(display, symbol)
                        if not code or not xtest.XTestFakeKeyEvent(display, code, down, 0):
                            raise RuntimeError("cannot synthesize key")
                    x.XSync(display, 0)

                                # Helper: return the window currently holding input focus.
                def focus():
                    window, revert = ul(), ctypes.c_int()
                    x.XGetInputFocus(display, ctypes.byref(window), ctypes.byref(revert))
                    return window.value

                                # Helper: intern an atom name on the test display.
                def atom(name):
                    return x.XInternAtom(display, name.encode(), 0)

                                # Helper: read 32-bit property values as a Python list.
                def property_values(window, name):
                    actual, count, remaining = ul(), ul(), ul()
                    format_ = ctypes.c_int()
                    data = ctypes.c_void_p()
                    status = x.XGetWindowProperty(
                        display, window, atom(name), 0, 100, 0, 0, ctypes.byref(actual),
                        ctypes.byref(format_), ctypes.byref(count), ctypes.byref(remaining),
                        ctypes.byref(data)
                    )
                    if status or not data.value or format_.value != 32:
                        if data.value:
                            x.XFree(data)
                        return []
                    values = list(ctypes.cast(data, ctypes.POINTER(ul))[:count.value])
                    x.XFree(data)
                    return values

                                # Helper: send a 32-bit EWMH client message to the root window.
                def message(window, name, *values):
                    event = Event()
                    event.client.type = 33
                    event.client.display = display
                    event.client.window = window
                    event.client.message_type = atom(name)
                    event.client.format = 32
                    for i, value in enumerate(values):
                        event.client.data.l[i] = value
                    if not x.XSendEvent(display, root, 0, (1 << 19) | (1 << 20),
                                        ctypes.byref(event)):
                        raise RuntimeError("cannot send client message")
                    x.XSync(display, 0)

                # Startup checks: bar/EWMH identity and single-WM replacement behavior.
                wait_for(lambda: "rwm bar" in names(), "bar creation")
                wait_for(lambda: property_values(root, "_NET_SUPPORTING_WM_CHECK"),
                         "EWMH manager identity")
                identity = property_values(root, "_NET_SUPPORTING_WM_CHECK")
                second = subprocess.run([str(ROOT / "rwm")], env=env, capture_output=True, text=True)
                assert second.returncode != 0 and "another window manager" in second.stderr
                assert property_values(root, "_NET_SUPPORTING_WM_CHECK") == identity

                # Create/manage clients and verify split/master tiling behavior.
                windows = [existing] + [
                    x.XCreateSimpleWindow(display, root, 20, 30, 200, 150, 0, 0, 0)
                    for _ in range(2)
                ]
                for window in windows[1:]:
                    x.XMapWindow(display, window)
                x.XSync(display, 0)
                wait_for(lambda: geometry(windows[0])[2] == 396 and
                         geometry(windows[1])[0] == 400 and geometry(windows[2])[0] == 400 and
                         geometry(windows[2])[1] > geometry(windows[1])[1],
                         "aspect-based split tiling")
                # Directional focus/move should follow geometry/tree layout.
                press(0xFFEB, 0xFF51)  # focus left
                wait_for(lambda: focus() == windows[0], "directional focus")
                press(0xFFEB, 0xFFE1, 0xFF53)  # move right
                wait_for(lambda: geometry(windows[0])[0] == 400, "directional move")
                press(0xFFEB, 0xFFE1, 0xFF51)  # move left again
                wait_for(lambda: geometry(windows[0])[0] == 0, "directional move back")
                # Master/stack layout and master-size adjustment checks.
                press(0xFFEB, 0x74)  # master/stack layout
                wait_for(lambda: geometry(windows[0])[2] == 476 and
                         geometry(windows[1])[0] == 480 and geometry(windows[2])[0] == 480,
                         "master and stack tiling")
                assert property_values(root, "_NET_CLIENT_LIST") == windows
                first, second_geo, third = [geometry(w) for w in windows]
                assert first[1] > 0 and second_geo[1] == first[1]
                assert third[1] > second_geo[1] and first[4] == 2

                # InputOnly windows must be mapped but never tiled as clients.
                input_only = x.XCreateWindow(display, root, 750, 580, 10, 10, 0,
                                             0, 2, None, 0, None)
                x.XMapWindow(display, input_only)
                x.XSync(display, 0)
                attributes = WindowAttributes()

                def input_window_mapped():
                    return (x.XGetWindowAttributes(display, input_only, ctypes.byref(attributes))
                            and attributes.map_state == 2)

                wait_for(input_window_mapped, "input-only window mapping")
                assert geometry(windows[0])[2] == 476, "input-only window was tiled"
                x.XDestroyWindow(display, input_only)
                x.XSync(display, 0)

                press(0xFFEB, 0xFFE3, 0x6C)  # increase master width
                wait_for(lambda: geometry(windows[0])[2] == 516, "master width adjustment")
                press(0xFFEB, 0xFFE3, 0x68)
                wait_for(lambda: geometry(windows[0])[2] == 476, "master width restoration")
                # Floating layout honors move/resize and size hints; tiling restores layout.
                press(0xFFEB, 0xFFE3, 0x20)  # floating layout
                x.XMoveResizeWindow(display, windows[0], 10, 40, 220, 180)
                x.XSync(display, 0)
                wait_for(lambda: geometry(windows[0])[:4] == (10, 40, 220, 180),
                         "floating layout")
                press(0xFFEB, 0x74)  # tiled layout
                wait_for(lambda: geometry(windows[0])[2] == 476, "return to tiled layout")

                # EWMH activation/focus and workspace move/view checks.
                message(windows[2], "_NET_ACTIVE_WINDOW", 1, 0)
                wait_for(lambda: focus() == windows[2], "activate stack window")
                current = focus()
                press(0xFFEB, 0x6A)  # Super+J
                wait_for(lambda: focus() in windows and focus() != current, "focus cycling")
                target = focus()
                press(0xFFEB, 0xFFE1, 0x32)  # move focused client to workspace 2
                wait_for(lambda: geometry(target)[0] < 0, "moving client to workspace 2")
                press(0xFFEB, 0x32)
                wait_for(lambda: geometry(target)[0] >= 0 and
                         all(geometry(w)[0] < 0 for w in windows if w != target),
                         "viewing workspace 2")

                # Floating toggle + size hints + Super-drag move/resize checks.
                press(0xFFEB, 0xFFE1, 0x20)  # toggle floating
                hints = SizeHints()
                hints.flags = (1 << 4) | (1 << 5) | (1 << 6)  # min, max, increments
                hints.min_width, hints.min_height = 200, 100
                hints.max_width, hints.max_height = 400, 300
                hints.width_inc, hints.height_inc = 20, 10
                x.XSetWMNormalHints(display, target, ctypes.byref(hints))
                x.XMoveResizeWindow(display, target, 80, 90, 277, 176)
                x.XSync(display, 0)
                wait_for(lambda: geometry(target)[:4] == (80, 90, 260, 170),
                         "floating size hints")
                hints.flags = 0
                x.XSetWMNormalHints(display, target, ctypes.byref(hints))
                x.XMoveResizeWindow(display, target, 80, 90, 260, 170)
                x.XSync(display, 0)
                wait_for(lambda: geometry(target)[:4] == (80, 90, 260, 170),
                         "floating configure request")
                assert xtest.XTestFakeMotionEvent(display, -1, 100, 110, 0)
                assert xtest.XTestFakeKeyEvent(display, x.XKeysymToKeycode(display, 0xFFEB), 1, 0)
                assert xtest.XTestFakeButtonEvent(display, 1, 1, 0)
                assert xtest.XTestFakeMotionEvent(display, -1, 160, 150, 0)
                assert xtest.XTestFakeButtonEvent(display, 1, 0, 0)
                assert xtest.XTestFakeKeyEvent(display, x.XKeysymToKeycode(display, 0xFFEB), 0, 0)
                x.XSync(display, 0)
                wait_for(lambda: geometry(target)[:4] == (140, 130, 260, 170),
                         "mouse move")
                assert xtest.XTestFakeMotionEvent(display, -1, 160, 150, 0)
                assert xtest.XTestFakeKeyEvent(display, x.XKeysymToKeycode(display, 0xFFEB), 1, 0)
                assert xtest.XTestFakeButtonEvent(display, 3, 1, 0)
                assert xtest.XTestFakeMotionEvent(display, -1, 190, 170, 0)
                assert xtest.XTestFakeButtonEvent(display, 3, 0, 0)
                assert xtest.XTestFakeKeyEvent(display, x.XKeysymToKeycode(display, 0xFFEB), 0, 0)
                x.XSync(display, 0)
                wait_for(lambda: geometry(target)[:4] == (140, 130, 290, 190),
                         "mouse resize")
                message(target, "_NET_WM_STATE", 1, atom("_NET_WM_STATE_FULLSCREEN"), 0)
                wait_for(lambda: geometry(target) == (0, 0, 800, 600, 0), "EWMH fullscreen")
                message(target, "_NET_WM_STATE", 0, atom("_NET_WM_STATE_FULLSCREEN"), 0)
                wait_for(lambda: geometry(target)[:4] == (140, 130, 290, 190),
                         "fullscreen geometry restoration")

                press(0xFFEB, 0x64)  # Super+D
                wait_for(lambda: "rwm launcher" in names(), "launcher")
                for key in b"demo":
                    press(key)
                press(0xFF0D)
                wait_for(launched.exists, "desktop application launch")
                wait_for(lambda: len(launched.read_text().splitlines()) >= 2,
                         "application environment")
                assert launched.read_text().splitlines() == [env["DISPLAY"], "x11"]

                protocol = ul(atom("WM_DELETE_WINDOW"))
                assert x.XSetWMProtocols(display, target, ctypes.byref(protocol), 1)
                x.XSync(display, 0)
                message(target, "_NET_CLOSE_WINDOW", 0, 0)

                def close_received():
                    while x.XPending(display):
                        event = Event()
                        x.XNextEvent(display, ctypes.byref(event))
                        if (event.client.type == 33 and event.client.window == target and
                                event.client.message_type == atom("WM_PROTOCOLS") and
                                event.client.data.l[0] == protocol.value):
                            return True
                    return False

                wait_for(close_received, "polite close protocol")
                x.XDestroyWindow(display, target)
                x.XSync(display, 0)
                press(0xFFEB, 0x31)
                wait_for(lambda: all(geometry(w)[0] >= 0 for w in windows if w != target),
                         "return to workspace 1")
                press(0xFFEB, 0xFFE1, 0x65)
                assert wm.wait(timeout=5) == 0
                print("X11 window management and launcher tests passed")
            finally:
                if wm is not None and wm.poll() is None:
                    wm.terminate()
                    wm.wait(timeout=5)
                if display:
                    x.XCloseDisplay(display)
                server.terminate()
                server.wait(timeout=5)
                server.stdout.close()


if __name__ == "__main__":
    main()
