#!/bin/sh
set -eu

cd "$(dirname "$0")"
make
if ! command -v dbus-run-session >/dev/null 2>&1; then
	echo "run.sh: dbus-run-session is required for an isolated desktop session" >&2
	exit 1
fi

display_file=$(mktemp "${TMPDIR:-/tmp}/rwm-display.XXXXXX")
xephyr_pid=
cleanup() {
	if [ -n "$xephyr_pid" ]; then
		kill "$xephyr_pid" 2>/dev/null || :
		wait "$xephyr_pid" 2>/dev/null || :
	fi
	rm -f "$display_file"
}
trap cleanup 0
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

# Xephyr chooses an unused display and writes its number only when ready.
Xephyr -displayfd 3 -screen 1280x720 -resizeable 3>"$display_file" &
xephyr_pid=$!
attempts=0
while [ ! -s "$display_file" ]; do
	if ! kill -0 "$xephyr_pid" 2>/dev/null; then
		echo "run.sh: Xephyr failed to start" >&2
		exit 1
	fi
	if [ "$attempts" -ge 100 ]; then
		echo "run.sh: timed out waiting for Xephyr" >&2
		exit 1
	fi
	sleep 0.1
	attempts=$((attempts + 1))
done

read -r display_number < "$display_file"
case "$display_number" in
	''|*[!0-9]*)
		echo "run.sh: Xephyr returned an invalid display number" >&2
		exit 1
		;;
esac
display=":$display_number"
echo "Xephyr is ready on $display. Open a terminal with: DISPLAY=$display xterm"
echo "Super+Enter: Kitty; Super+D: launcher; Super+Shift+E: quit."
# D-Bus-activated apps must not reuse the surrounding desktop's session bus.
env -u WAYLAND_DISPLAY DISPLAY="$display" GDK_BACKEND=x11 QT_QPA_PLATFORM=xcb \
	XDG_SESSION_TYPE=x11 dbus-run-session -- ./rwm
