#!/usr/bin/env python3
"""Exercise a fragmented i3bar stream, Pango rendering and click replies."""

import ctypes
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from test_shortcut import ROOT, wait_for
# Entry point: build a temp rwm with a fake status command and verify behavior.
def main():
    with tempfile.TemporaryDirectory(prefix="rwm-status-test-") as directory:
        temp = Path(directory)
        project = temp / "project"
        project.mkdir()
        (project / "src").mkdir()
        for path in (ROOT / "src").glob("*.[ch]"):
            shutil.copyfile(path, project / "src" / path.name)
        for name in ("Makefile", "config.mk"):
            shutil.copyfile(ROOT / name, project / name)
        click_file = temp / "click.json"
        script = temp / "status-source.py"
        script.write_text(
            "import json, os, sys, time\n"
            "sys.stdout.write('{\"version\":1,\"click_events\":true}\\n[\\n')\n"
            "frame = '[{\"full_text\":\"prep\"}' + ' ' * 16384 + ']'\n"
            "sys.stdout.write(','.join([frame] * 80) + ',[\\n')\n"
            "sys.stdout.flush()\n"
            "time.sleep(0.1)\n"
            "block = {'full_text':'<b>TEST</b>', 'markup':'pango', "
            "'name':'test', 'instance':'one', 'color':'#eeeeee', "
            "'background':'#224466', 'border':'#ffffff', 'min_width':80, "
            "'align':'center', 'separator':False, 'separator_block_width':9}\n"
            "sys.stdout.write(json.dumps(block) + '\\n]')\n"
            "sys.stdout.flush()\n"
            "assert sys.stdin.readline().strip() == '['\n"
            "event = json.loads(sys.stdin.readline())\n"
            "open(os.environ['RWM_STATUS_CLICK'], 'w').write(json.dumps(event))\n"
            "sys.stdout.write(',[{\"name\":\"missing-full-text\"}]')\n"
            "sys.stdout.flush()\n"
            "time.sleep(10)\n"
        )
        config = (ROOT / "config.h").read_text()
        original = "static char *const status_command[] = { NULL };"
        assert original in config
        config = config.replace(
            original, f'static char *const status_command[] = {{ "python3", "{script}", NULL }};'
        )
        (project / "config.h").write_text(config)
        subprocess.run(["make", "-C", str(project)], check=True, stdout=subprocess.DEVNULL)

        x = ctypes.CDLL("libX11.so.6")
        xtest = ctypes.CDLL("libXtst.so.6")
        d, ul, ui = ctypes.c_void_p, ctypes.c_ulong, ctypes.c_uint
        x.XOpenDisplay.argtypes = [ctypes.c_char_p]
        x.XOpenDisplay.restype = d
        x.XDefaultRootWindow.argtypes = [d]
        x.XDefaultRootWindow.restype = ul
        x.XQueryTree.argtypes = [d, ul, ctypes.POINTER(ul), ctypes.POINTER(ul),
                                 ctypes.POINTER(ctypes.POINTER(ul)), ctypes.POINTER(ui)]
        x.XFetchName.argtypes = [d, ul, ctypes.POINTER(ctypes.c_void_p)]
        x.XFree.argtypes = [ctypes.c_void_p]
        x.XSync.argtypes = [d, ctypes.c_int]
        x.XCloseDisplay.argtypes = [d]
        x.XGetImage.argtypes = [d, ul, ctypes.c_int, ctypes.c_int, ui, ui, ul, ctypes.c_int]
        x.XGetImage.restype = d
        x.XGetPixel.argtypes = [d, ctypes.c_int, ctypes.c_int]
        x.XGetPixel.restype = ul
        x.XDestroyImage.argtypes = [d]
        x.XKeysymToKeycode.argtypes = [d, ul]
        x.XKeysymToKeycode.restype = ctypes.c_ubyte
        xtest.XTestFakeMotionEvent.argtypes = [d, ctypes.c_int, ctypes.c_int, ctypes.c_int, ul]
        xtest.XTestFakeButtonEvent.argtypes = [d, ui, ctypes.c_int, ul]
        xtest.XTestFakeKeyEvent.argtypes = [d, ui, ctypes.c_int, ul]

        with tempfile.TemporaryFile(mode="w+") as errors:
            server = subprocess.Popen(
                ["Xvfb", "-displayfd", "1", "-screen", "0", "800x600x24", "-nolisten", "tcp"],
                stdout=subprocess.PIPE, text=True,
            )
            wm = None
            display = None
            try:
                number = server.stdout.readline().strip()
                assert number.isdigit(), "Xvfb failed"
                env = os.environ.copy()
                env.update(DISPLAY=f":{number}", RWM_STATUS_CLICK=str(click_file))
                display = x.XOpenDisplay(env["DISPLAY"].encode())
                assert display
                root = x.XDefaultRootWindow(display)
                wm = subprocess.Popen([str(project / "rwm")], env=env, stderr=errors)

                # Helper: find the rwm bar window by name.
                def bar_exists():
                    root_return, parent, count = ul(), ul(), ui()
                    children = ctypes.POINTER(ul)()
                    assert x.XQueryTree(display, root, ctypes.byref(root_return),
                                        ctypes.byref(parent), ctypes.byref(children),
                                        ctypes.byref(count))
                    found = 0
                    for i in range(count.value):
                        name = ctypes.c_void_p()
                        if x.XFetchName(display, children[i], ctypes.byref(name)) and name.value:
                            if ctypes.string_at(name.value) == b"rwm bar":
                                found = children[i]
                            x.XFree(name)
                    if children:
                        x.XFree(children)
                    return found

                wait_for(bar_exists, "status bar")
                bar = bar_exists()

                # Helper: sample a pixel to confirm the block background was painted.
                def background_rendered():
                    image = x.XGetImage(display, bar, 715, 2, 1, 1,
                                        ctypes.c_ulong(-1).value, 2)
                    if not image:
                        return False
                    pixel = x.XGetPixel(image, 0, 0)
                    x.XDestroyImage(image)
                    return pixel == 0x224466

                wait_for(background_rendered, "Pango status block background")

                # Helper: detect non-background pixels indicating Pango text render.
                def text_rendered():
                    image = x.XGetImage(display, bar, 730, 3, 42, 12,
                                        ctypes.c_ulong(-1).value, 2)
                    if not image:
                        return False
                    pixels = {x.XGetPixel(image, px, py) for py in range(12)
                              for px in range(42)}
                    x.XDestroyImage(image)
                    return any(pixel not in (0x224466, 0xFFFFFF) for pixel in pixels)

                wait_for(text_rendered, "Pango markup text")

                # Helper: synthesize a click and wait for the status command to log it.
                def click_received():
                    if wm.poll() is not None:
                        raise RuntimeError("window manager exited")
                    xtest.XTestFakeMotionEvent(display, -1, 750, 8, 0)
                    xtest.XTestFakeKeyEvent(display, x.XKeysymToKeycode(display, 0xFFE1), 1, 0)
                    xtest.XTestFakeButtonEvent(display, 1, 1, 0)
                    xtest.XTestFakeButtonEvent(display, 1, 0, 0)
                    xtest.XTestFakeKeyEvent(display, x.XKeysymToKeycode(display, 0xFFE1), 0, 0)
                    x.XSync(display, 0)
                    return click_file.exists() and click_file.stat().st_size

                wait_for(click_received, "status block click")
                click = json.loads(click_file.read_text())
                assert click["name"] == "test" and click["instance"] == "one"
                assert click["button"] == 1 and click["x"] == 750
                assert "Shift" in click["modifiers"]
                assert click["width"] == 80 and click["height"] > 0
                assert 0 <= click["relative_x"] < click["width"]

                # Helper: wait for rwm to report a malformed status frame.
                def invalid_reported():
                    errors.seek(0)
                    return "invalid status block" in errors.read()

                wait_for(invalid_reported, "malformed status error")
                assert wm.poll() is None
                for key, down in [(0xFFEB, 1), (0xFFE1, 1), (0x65, 1),
                                  (0x65, 0), (0xFFE1, 0), (0xFFEB, 0)]:
                    xtest.XTestFakeKeyEvent(display, x.XKeysymToKeycode(display, key), down, 0)
                x.XSync(display, 0)
                assert wm.wait(timeout=5) == 0
                print("i3bar stream, Pango and click tests passed")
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
