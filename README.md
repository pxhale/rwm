# rwm

rwm is a small, teaching-oriented X11 window manager in C11, inspired by
[dwm](https://dwm.suckless.org/). It is a personal learning project, **not
intended for real-world use**. It currently provides a master/stack tiling
layout, floating windows, nine workspaces, a desktop-entry launcher, and a
simple workspace/title/clock bar.

## Dependencies and build

Install a C compiler, make, pkg-config, Xlib and GLib/GIO development files,
Xephyr, D-Bus, and test terminals:

```sh
# Debian / Ubuntu
sudo apt install build-essential pkg-config libx11-dev libglib2.0-dev \
  xserver-xephyr dbus-daemon xterm kitty

# Fedora
sudo dnf install gcc make pkgconf-pkg-config libX11-devel glib2-devel \
  xorg-x11-server-Xephyr dbus-daemon xterm kitty

# Arch Linux
sudo pacman -S base-devel pkgconf libx11 glib2 xorg-server-xephyr dbus xterm kitty
```

```sh
make
make test
```

`make test` checks server-independent geometry and modifier helpers. For the
optional X11 integration tests, install Python 3, Xvfb, and the libXtst
runtime, then run `make test-x11`:

- Debian/Ubuntu: `python3 xvfb libxtst6`
- Fedora: `python3 xorg-x11-server-Xvfb libXtst`
- Arch: `python xorg-server-xvfb libxtst`

The integration tests use temporary X servers and test applications; they
cover window management, keyboard and mouse controls, fullscreen, the launcher,
and launch failures. `config.mk` controls compiler flags and library paths.
Edit `config.h` and rebuild to change keybindings, colors, font, border width,
and terminal command.

## Run safely inside Xephyr

Run this from a terminal in your existing desktop session:

```sh
./run.sh
```

The script builds rwm, starts a 1280x720 Xephyr on an automatically selected
unused display, and prints an exact `DISPLAY=... xterm` command for another
terminal. It waits for the nested server, then runs rwm on a separate D-Bus
session with X11 backends selected; it stops Xephyr when rwm exits. Click
inside Xephyr and press **Super+Enter** for Kitty or **Super+P** for the
launcher. Errors are printed in the terminal running the script.

Alternatively, start each process manually. Choose an unused display number
if `:2` is already taken, and wait for Xephyr to appear before starting rwm:

```sh
Xephyr :2 -screen 1280x720 -resizeable &
env -u WAYLAND_DISPLAY DISPLAY=:2 GDK_BACKEND=x11 QT_QPA_PLATFORM=xcb \
  XDG_SESSION_TYPE=x11 dbus-run-session -- ./rwm &
DISPLAY=:2 xterm &
```

To check the exclusive root-window claim, run `DISPLAY=:2 ./rwm` again, or
substitute the display printed by the script. It should report another window
manager and exit unsuccessfully. Press **Super+Shift+Q** to exit rwm; close
Xephyr yourself when using the manual commands.

Xephyr and a separate D-Bus session reduce interference with the existing
desktop; they are **not a security sandbox**. Launched programs still have
your user permissions and may access shared files, the system bus, or other
services. In particular, running `./rwm` directly without a separate D-Bus
session can activate an existing application on your regular desktop. Use
only trusted clients. An application that ignores the X11 backend settings may
still fail or choose another display.

## Controls

| Shortcut | Action |
| --- | --- |
| Super+Enter | Open Kitty on the nested X server |
| Super+P | Open the desktop-entry application launcher |
| Super+J / K | Focus next / previous window |
| Super+H / L | Decrease / increase master width |
| Super+T | Tiled layout for the current workspace |
| Super+Shift+Space | Floating layout for the current workspace |
| Super+Space | Toggle floating for the focused window |
| Super+F | Toggle fullscreen for the focused window |
| Super+1–9 | View a workspace |
| Super+Shift+1–9 | Move the focused window to a workspace |
| Super+Shift+C | Close the focused window |
| Super+Shift+Q | Quit rwm |
| Super+left drag | Float and move a window |
| Super+right drag | Float and resize a window |

Focus follows the pointer as well as the keyboard. Click a workspace number in
the bar to switch to it. The bar displays workspace numbers, the current layout,
the focused window title, and the local date and time.

The launcher searches installed XDG `.desktop` application entries by name,
using GIO to interpret and launch them. Type to filter, use Up/Down to select,
Enter to launch, or Escape to cancel. Applications marked as hidden by the
desktop-entry rules are omitted. GIO handles desktop-file execution and
D-Bus activation; terminal applications may require `xterm`. Kitty must be on
`PATH` for the terminal shortcut. Lock and Num Lock are ignored when matching
shortcuts.

## How it works

`src/rwm.c` selects `SubstructureRedirectMask` on the default root window. The
X server then sends map and configure requests to rwm instead of immediately
acting on them. rwm adopts already mapped windows, keeps a client list, tiles
visible clients, forwards floating-window requests, and removes withdrawn or
destroyed clients. Inactive workspaces are moved off-screen, rather than
unmapped, so their unmap notifications cannot be mistaken for client
withdrawal. X errors are asynchronous: an error handler and `XSync` detect an
existing window manager and failed startup key grabs.

Passive key and mouse grabs deliver bindings independently of the focused
client. `WM_DELETE_WINDOW`, `WM_TAKE_FOCUS`, and a small set of EWMH properties
and messages support application focus, closing, workspaces, and fullscreen.
The bar is an override-redirect X window drawn with Xlib; its clock is refreshed
by the event loop. `src/launcher.c` is a separate launcher mode of the same
binary: it draws an override-redirect menu, grabs the keyboard, and uses GIO
for desktop entries. Forked programs inherit the nested display; the OS reaps
exited children. `src/helpers.c` contains the small server-independent pieces.

### Deliberate simplifications relative to dwm and full desktop WMs

- One X screen is managed as a single monitor. Multi-monitor layouts and
  per-monitor bars are not implemented.
- There are nine exclusive workspaces, not dwm's combinable tag bitsets.
  Layout and master width are saved per workspace, but focus history is not.
- The only layouts are a fixed one-master/stack split and floating. There is
  no window decoration, tabbing, stacking layout, or interactive bar status
  protocol such as i3bar's JSON protocol.
- EWMH and ICCCM support is partial: there is no complete window type, dock,
  tray, urgency, clipboard, or session-management implementation. Fixed-size
  and transient windows start floating; floating windows honor basic minimum,
  maximum, and resize-increment hints, but tiled windows and aspect-ratio hints
  are not fully handled.
- The bar uses an X core font, so non-ASCII window titles may not render
  correctly. Launcher input uses XIM/UTF-8 when available, but available font
  glyphs depend on the X server.
- Key grabs are set up once; keyboard/modifier map changes require restarting
  rwm. Runtime X protocol errors are logged; Xlib's fatal I/O handling applies
  if the X server disappears.
- The launcher is started through Linux's `/proc/self/exe`; other Unix systems
  would need a different way to locate the executable.

## Roadmap

1. Improve ICCCM/EWMH compatibility, including window types and size hints.
2. Add multiple monitors and per-monitor workspaces.
3. Add configurable status commands or the i3bar protocol and a system tray.
4. Improve layout controls, focus history, theming, and Unicode rendering.

## License suggestion

For publication, consider the MIT license: its short, permissive terms suit a
small educational project and are similar in spirit to dwm's MIT-style
license. Choose a license and add its complete text and copyright notice before
publishing. If you later copy dwm code, retain its applicable copyright and
license notices; inspiration alone does not require copying its source.
