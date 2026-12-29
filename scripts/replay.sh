#!/bin/sh
# Plays a recording made with "record-input = yes" again:
#   scripts/replay.sh FILE.script [build/pagemoth]
# It runs on copies of the documents, with settings and history of its own, and
# with stand-ins for what would print, open a browser or go to the network, so
# that playing it changes nothing. On a desktop it plays on the real screen and
# graphics driver (leave the mouse alone); without one, on a virtual display.
set -eu
[ $# -ge 1 ] || { echo "usage: scripts/replay.sh FILE.script [pagemoth]" >&2; exit 2; }
[ -r "$1" ] || { echo "replay: cannot read $1" >&2; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd)
app=${2:-$root/build/pagemoth}
[ -x "$app" ] || { echo "replay: no program at $app (make first)" >&2; exit 2; }
app=$(cd "$(dirname "$app")" && pwd)/$(basename "$app")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mkdir -p "$work/home" "$work/docs" "$work/bin"
for name in lp lpstat xdg-open open curl; do
	printf '#!/bin/sh\nexit 1\n' >"$work/bin/$name"
	chmod +x "$work/bin/$name"
done

# each document is copied, and the recording told to open the copy
n=0
: >"$work/replay.script"
while IFS= read -r line || [ -n "$line" ]; do
	case $line in
	"at "*" open "*)
		at=${line%% open *}
		path=${line#* open }
		if [ -f "$path" ]; then
			n=$((n + 1))
			mkdir -p "$work/docs/$n"
			cp "$path" "$work/docs/$n/"
			line="$at open $work/docs/$n/$(basename "$path")"
		else
			echo "replay: $path is not here; put it there to play this faithfully" >&2
			line="# missing: $path"
		fi
		;;
	esac
	printf '%s\n' "$line" >>"$work/replay.script"
done <"$1"

# your key bindings and settings, without what records, listens or starts programs
config=${XDG_CONFIG_HOME:-$HOME/.config}/pagemoth/config
if [ -f "$config" ]; then
	mkdir -p "$work/home/config/pagemoth"
	grep -v -E '^[[:space:]]*(record-input|remote-control|editor)[[:space:]]*=' "$config" >"$work/home/config/pagemoth/config" || true
fi

export HOME="$work/home" XDG_STATE_HOME="$work/home/state" XDG_CONFIG_HOME="$work/home/config"
export PATH="$work/bin:$PATH"
cd "$work"
status=0
if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] || ! command -v xvfb-run >/dev/null 2>&1; then
	"$app" --script replay.script || status=$?
else
	LIBGL_ALWAYS_SOFTWARE=1 xvfb-run -a -s '-screen 0 1920x1200x24' "$app" --script replay.script || status=$?
fi
if [ $status -eq 0 ]; then echo "replay: played to the end"; else echo "replay: ended with status $status"; fi
exit $status
