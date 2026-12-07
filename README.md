# rwm

rwm is a small, teaching-oriented X11 window manager in C11, inspired by
[dwm](https://dwm.suckless.org/). It is a personal learning project, **not
intended for real-world use**. It provides i3-inspired directional controls,
automatic split tiling, a master/stack alternative, floating windows, nine
workspaces, a desktop-entry launcher, and per-monitor status bars.

## Dependencies and build

Install a C compiler, make, pkg-config, Xlib, XRandR, GLib/GIO, JSON-GLib,
Pango and Xft development files, Xephyr, D-Bus, and test terminals:

```sh
# Debian / Ubuntu
sudo apt install build-essential pkg-config libx11-dev libxrandr-dev \
  libglib2.0-dev libjson-glib-dev libpango1.0-dev libxft-dev \
  xserver-xephyr dbus-daemon xterm kitty

# Fedora
sudo dnf install gcc make pkgconf-pkg-config libX11-devel libXrandr-devel \
  glib2-devel json-glib-devel pango-devel libXft-devel \
  xorg-x11-server-Xephyr dbus-daemon xterm kitty

# Arch Linux
sudo pacman -S base-devel pkgconf libx11 libxrandr glib2 json-glib pango \
  libxft xorg-server-xephyr dbus xterm kitty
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
status-stream rendering and clicks, and simulated monitor hotplug.
`config.mk` controls compiler flags and library paths.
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
inside Xephyr and press **Super+Enter** for Kitty or **Super+D** for the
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
manager and exit unsuccessfully. Press **Super+Shift+E** to exit rwm; close
Xephyr yourself when using the manual commands.

Xephyr and a separate D-Bus session reduce interference with the existing
desktop; they are **not a security sandbox**. Launched programs still have
your user permissions and may access shared files, the system bus, or other
services. In particular, running `./rwm` directly without a separate D-Bus
session can activate an existing application on your regular desktop. Use
only trusted clients. An application that ignores the X11 backend settings may
still fail or choose another display.

## Controls

| Shortcut                            | Action                                           |
| ----------------------------------- | ------------------------------------------------ |
| Super+Enter                         | Open Kitty on the nested X server                |
| Super+D                             | Open the desktop-entry application launcher      |
| Super+J / K / L / ; or arrow keys   | Focus left / down / up / right                   |
| Super+Shift+J / K / L / ; or arrows | Move the focused window in that direction        |
| Super+E                             | Automatic split tiling for the current workspace |
| Super+T                             | Master/stack tiling for the current workspace    |
| Super+Ctrl+H / L                    | Decrease / increase master width                 |
| Super+Ctrl+Space                    | Floating layout for the current workspace        |
| Super+Shift+Space                   | Toggle floating for the focused window           |
| Super+Space                         | Switch focus between floating and tiled windows  |
| Super+F                             | Toggle fullscreen for the focused window         |
| Super+1–9                           | View a workspace                                 |
| Super+Shift+1–9                     | Move the focused window to a workspace           |
| Super+Shift+Q or Super+Shift+C      | Close the focused window                         |
| Super+Shift+E                       | Quit rwm                                         |
| Super+left drag                     | Float and move a window                          |
| Super+right drag                    | Float and resize a window                        |

Focus follows the pointer as well as the keyboard. Each monitor shows a
workspace; focusing a window or clicking a bar activates its monitor. Selecting
an already-visible workspace focuses its monitor. Click a workspace number in
the bar to switch to it. The bar displays workspace numbers, the current layout,
the focused window title, and the local date and time by default.

Automatic tiling splits the focused tiled window horizontally if it is at
least as wide as it is tall, or vertically otherwise. This mirrors the
aspect-ratio idea of [autotiling](https://github.com/nwg-piotr/autotiling),
without running its script or using its code. Directional moves swap tiled
windows; floating windows move in small steps.

The launcher searches installed XDG `.desktop` application entries by name,
using GIO to interpret and launch them. Type to filter, use Up/Down to select,
Enter to launch, or Escape to cancel. Applications marked as hidden by the
desktop-entry rules are omitted. GIO handles desktop-file execution and
D-Bus activation; terminal applications may require `xterm`. Kitty must be on
`PATH` for the terminal shortcut. Lock and Num Lock are ignored when matching
shortcuts.

### Status command

The built-in clock is used until a command is configured. To use an external
i3bar JSON producer, install it, set its argument vector in `config.h`, and
rebuild:

```c
static char *const status_command[] = { "i3status", NULL };
```

The command must emit an i3bar version 1 header followed by its stream of
status-block arrays. Blocks support text, short text, colors, backgrounds,
borders, width and alignment, urgency, separators, Pango markup, and click
events when requested in the header. Commands run directly without a shell;
use an explicit shell command only when you need shell syntax. The same status
stream is drawn on each monitor. Invalid output or an exited command is
reported on stderr and shown as an error in the bar. A status message or click
queue is limited to 1 MiB.
Each update may contain at most 1,024 blocks.

## How it works

`src/rwm.c` selects `SubstructureRedirectMask` on the default root window. The
X server then sends map and configure requests to rwm instead of immediately
acting on them. rwm adopts already mapped windows, keeps a client list, tiles
visible clients, forwards floating-window requests, and removes withdrawn or
destroyed clients. A split tree records the automatic layout separately for
each workspace. Inactive workspaces are moved off-screen, rather than
unmapped, so their unmap notifications cannot be mistaken for client
withdrawal. X errors are asynchronous: an error handler and `XSync` detect an
existing window manager and failed startup key grabs.

Passive key and mouse grabs deliver bindings independently of the focused
client. `WM_DELETE_WINDOW`, `WM_TAKE_FOCUS`, and a small set of EWMH properties
and messages support application focus, closing, workspaces, and fullscreen.
XRandR 1.5 supplies monitor geometries and change notifications; each monitor
gets an override-redirect bar. The event loop also reads an optional i3bar JSON
stream without blocking X events. `src/launcher.c` is a separate launcher mode of the same
binary: it draws an override-redirect menu, grabs the keyboard, and uses GIO
for desktop entries. Forked programs inherit the nested display; rwm reaps
exited children. `src/helpers.c` contains the small server-independent pieces.

### Deliberate simplifications relative to dwm and full desktop WMs

- One X screen is managed. XRandR 1.5 monitors have independent visible
  workspaces and bars; if XRandR 1.5 is unavailable, the root screen is used
  as one monitor. There can be at most nine monitors.
- There are nine exclusive workspaces, not dwm's combinable tag bitsets.
  Layout, split tree, and master width are saved per workspace, but focus
  history is not.
- The layouts are automatic splits, one-master/stack, and floating. Unlike i3,
  directional tiled moves swap windows instead of restructuring containers.
  There is no window decoration, tabbed or stacked layout, runtime i3
  configuration, or IPC compatibility.
- EWMH and ICCCM support is partial: there is no complete window type, dock,
  tray, urgency, clipboard, or session-management implementation. Fixed-size
  and transient windows start floating; floating windows honor basic minimum,
  maximum, and resize-increment hints, but tiled windows and aspect-ratio hints
  are not fully handled.
- Workspace labels and window titles use an X core font, so non-ASCII titles
  may not render correctly. Status blocks use Pango/Xft; launcher input uses
  XIM/UTF-8 when available.
- The bar is always visible outside fullscreen, so status-command stop/continue
  signals for hidden bars are not used. There is no system tray.
- Key grabs are set up once; keyboard/modifier map changes require restarting
  rwm. Runtime X protocol errors are logged; Xlib's fatal I/O handling applies
  if the X server disappears.
- The launcher is started through Linux's `/proc/self/exe`; other Unix systems
  would need a different way to locate the executable.

## Roadmap

1. Improve ICCCM/EWMH compatibility, including window types and size hints.
2. Add tabbed/stacked layouts and i3-style container restructuring.
3. Add a system tray, focus history, theming, and Unicode title rendering.
4. Test physical monitor hotplug across more X servers and GPU drivers.

## License

This project is licensed under the GNU General Public License v3.0. See the [LICENSE](LICENSE) file for details.
