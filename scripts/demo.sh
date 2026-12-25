#!/bin/sh
# Films the program going through docs/demo.script and writes an animated WebP,
# the one the README shows. Needs ffmpeg, and on Linux without a display xvfb-run.
#
#   scripts/demo.sh [OUT.webp]        from a built build/pagemoth
set -eu
cd "$(dirname "$0")/.."
root=$PWD
out=${1:-build/demo.webp}
case $out in /*) ;; *) out=$root/$out ;; esac
command -v ffmpeg >/dev/null || { echo "demo.sh: needs ffmpeg" >&2; exit 1; }
width=800 height=600
dir=$root/build/demo
rm -rf "$dir"
mkdir -p "$dir/home/Books" "$dir/home/config/pagemoth" "$dir/home/state/pagemoth" "$(dirname "$out")"
python3 -I tests/ui/make_pdf.py "$dir/docs"
cp "$dir/docs/book.pdf" "$dir/home/Books/Shared Queues.pdf"
cp "$dir/docs/notes.pdf" "$dir/home/Books/Notes.pdf"
cp "$dir/docs/book.pdf" "$dir/home/Books/Scheduling work fairly across many shared queues.pdf"
printf 'toolbar = always\nfit = width\n' >"$dir/home/config/pagemoth/config"
printf '#window %s %s\n' "$width" "$height" >"$dir/home/state/pagemoth/history"
cp docs/demo.script "$dir/demo.script"
cd "$dir"
mkfifo film
ffmpeg -loglevel error -y -f rawvideo -pixel_format rgba -video_size "${width}x$height" -framerate 20 -i film \
	-c:v libwebp_anim -lossless 1 -compression_level 3 -loop 0 "$out" &
encoder=$!
trap 'kill $encoder 2>/dev/null || :' EXIT
wrap=
[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] || [ "$(uname)" != Linux ] || wrap='xvfb-run -a -s "-screen 0 1280x1024x24"'
(
	export HOME="$dir/home" XDG_STATE_HOME="$dir/home/state" XDG_CONFIG_HOME="$dir/home/config"
	eval "$wrap \"\$root/build/pagemoth\" --theme light --script demo.script 'home/Books/Shared Queues.pdf' home/Books/Notes.pdf 'home/Books/Scheduling work fairly across many shared queues.pdf'"
)
wait $encoder
trap - EXIT
ls -l "$out"
